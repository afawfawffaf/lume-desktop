#include "platform/windows/lx_sync_runner.h"
#include "platform/windows/text_util.h"
#include "vendor/nlohmann/json.hpp"

#include <windows.h>

#include <filesystem>

#include <stdexcept>
#include <string>
#include <vector>

namespace lume::platform::windows {
namespace {
constexpr const char* kProgressPrefix = "LVP ";
constexpr const char* kFinishedPrefix = "LVEND ";
// 本 fork：歌单列表。一次性输出后进程即退出。
constexpr const char* kListsPrefix = "LVLISTS ";
constexpr std::size_t kMaxLineBytes = 256 * 1024; // Up to 200 playlist names, including UTF-8.

HANDLE AsHandle(void* value) { return static_cast<HANDLE>(value); }

std::wstring Quote(const std::wstring& value) {
    std::wstring result=L"\"";
    std::size_t slashes=0;
    for(const auto ch:value) {
        if(ch==L'\\'){++slashes;continue;}
        result.append(ch==L'"'?slashes*2+1:slashes,L'\\');
        result+=ch;slashes=0;
    }
    result.append(slashes*2,L'\\');result+=L'"';
    return result;
}

// The interpreter shipped next to the program, when the build includes one. A
// portable copy removes the most common setup failure, so it is preferred over
// whatever the machine happens to have on PATH.
std::wstring BundledPython() {
    wchar_t module[MAX_PATH * 2]{};
    const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    if (!length || length >= std::size(module)) return {};
    auto path = std::filesystem::path(module).parent_path() / L"python-runtime" / L"python.exe";
    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ? std::wstring{} : path.wstring();
}

// The helper needs an interpreter; Lume uses its own when one is shipped and
// otherwise whatever the machine has on PATH.
std::wstring FindPython() {
    if (auto bundled = BundledPython(); !bundled.empty()) return bundled;
    wchar_t buffer[MAX_PATH * 2]{};
    const DWORD length = SearchPathW(nullptr, L"python.exe", nullptr,
                                     static_cast<DWORD>(std::size(buffer)), buffer, nullptr);
    if (length > 0 && length < std::size(buffer)) return buffer;
    return L"python.exe";
}

// True when an interpreter can actually be started. A bundled copy counts even
// though it is not on PATH; without one the bare name is resolved through the
// shell, and a failure there means the helper never runs at all.
bool HasPython() {
    if (!BundledPython().empty()) return true;
    wchar_t buffer[MAX_PATH * 2]{};
    return SearchPathW(nullptr, L"python.exe", nullptr, static_cast<DWORD>(std::size(buffer)),
                       buffer, nullptr) > 0;
}

void CloseHandleIf(void*& value) {
    if (value) {
        CloseHandle(AsHandle(value));
        value = nullptr;
    }
}
} // namespace

LxSyncRunner::LxSyncRunner(std::function<void()> wake) : wake_(std::move(wake)) {}

LxSyncRunner::~LxSyncRunner() {
    Stop();
    if (reader_.joinable()) reader_.join();
}

bool LxSyncRunner::Running() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return running_;
}

bool LxSyncRunner::Start(const std::wstring& script, const std::wstring& outputDirectory) {
    return Start(script, outputDirectory, L"");
}

bool LxSyncRunner::Start(const std::wstring& script, const std::wstring& outputDirectory,
                         const std::wstring& arguments) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (running_) return false;
    }
    if (GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    // A machine without Python cannot run the helper at all. Checking here turns
    // that into an immediate, specific answer instead of a child process that
    // fails to start and leaves the page saying only "unavailable".
    if (!HasPython()) {
        // Reported as a finished-with-error event rather than only returning
        // false, so the page can say what is missing instead of "unavailable".
        LxSyncEvent failed;
        failed.finished = true;
        failed.failed = true;
        failed.error = "missing-python";
        {
            std::lock_guard<std::mutex> lock(mutex_);
            events_.push_back(std::move(failed));
        }
        if (wake_) wake_();
        return false;
    }

    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &attributes, 0)) return false;
    if (!SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0)) {
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        return false;
    }

    HANDLE nullInput = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes,
                                   OPEN_EXISTING, 0, nullptr);

    std::wstring command = Quote(FindPython()) + L" -I -B " + Quote(script) +
                           L" --out " + Quote(outputDirectory);
    // 本 fork：附加参数（--list-playlists 或 --list <id>）。
    if (!arguments.empty()) command += L" " + arguments;

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = nullInput == INVALID_HANDLE_VALUE ? nullptr : nullInput;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;
    PROCESS_INFORMATION info{};
    const BOOL created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                        nullptr, nullptr, &startup, &info);
    CloseHandle(writePipe);
    if (nullInput != INVALID_HANDLE_VALUE) CloseHandle(nullInput);
    if (!created) {
        CloseHandle(readPipe);
        return false;
    }
    CloseHandle(info.hThread);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        process_ = info.hProcess;
        pipe_ = readPipe;
        running_ = true;
        finished_ = false;
        stopping_ = false;
        events_.clear();
    }
    // Assigning to a joinable std::thread calls std::terminate, and a completed
    // read loop leaves its thread joinable until someone collects it, so a
    // second sync has to retire the previous one first.
    if (reader_.joinable()) reader_.join();
    reader_ = std::thread([this] { ReadLoop(); });
    return true;
}

void LxSyncRunner::ReadLoop() {
    bool finished = false;
    try {
        ReadLines(finished);
    } catch (...) {
        // A helper that dies must still settle the run; the page is waiting for
        // a finished event and nothing else will produce one.
    }
    DWORD exitCode = 1;
    if (process_) {
        WaitForSingleObject(AsHandle(process_), 5000);
        GetExitCodeProcess(AsHandle(process_), &exitCode);
    }
    if (!finished) {
        LxSyncEvent event;
        event.finished = true;
        event.failed = true;
        event.error = exitCode == 0 ? "sync-incomplete" : "sync-failed";
        Push(std::move(event));
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
    }
    CloseHandleIf(pipe_);
    CloseHandleIf(process_);
    if (wake_) wake_();
}

void LxSyncRunner::ReadLines(bool& finished) {
    std::string pending;
    bool discardLine=false;
    char buffer[4096];
    for (;;) {
        DWORD read = 0;
        const bool ok = ReadFile(AsHandle(pipe_), buffer, static_cast<DWORD>(sizeof(buffer)), &read, nullptr) != FALSE;
        if (!ok || read == 0) break;
        pending.append(buffer, read);
        if(discardLine) {
            const auto end=pending.find('\n');
            if(end==std::string::npos){pending.clear();continue;}
            pending.erase(0,end+1);discardLine=false;
        }
        std::size_t newline = 0;
        while ((newline = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.size() > kMaxLineBytes) continue;
            auto trim = [](std::string& value, const char* prefix) {
                const std::size_t size = std::char_traits<char>::length(prefix);
                if (value.size() < size || value.compare(0, size, prefix) != 0) return false;
                value.erase(0, size);
                return true;
            };
            try {
                if (trim(line, kProgressPrefix)) {
                    const auto json = nlohmann::json::parse(line);
                    LxSyncEvent event;
                    event.stage = json.value("stage", std::string());
                    event.done = json.value("done", std::int64_t{0});
                    const auto activity = json.value("activity", std::string{});
                    if (activity.size() <= 512) event.activity = activity;
                    event.total = json.value("total", std::int64_t{0});
                    Push(std::move(event));
                } else if (trim(line, kListsPrefix)) {
                    // 本 fork：歌单列表。原样带回给宿主解析。
                    const auto json = nlohmann::json::parse(line);
                    LxSyncEvent event;
                    event.finished = true;
                    event.stage = "lists";
                    event.lists = json.dump();
                    event.error = json.value("error", std::string());
                    event.failed = !event.error.empty();
                    Push(std::move(event));
                    finished = true;
                } else if (trim(line, kFinishedPrefix)) {
                    const auto json = nlohmann::json::parse(line);
                    LxSyncEvent event;
                    event.finished = true;
                    event.stage = json.value("stage", std::string());
                    event.ok = json.value("ok", std::int64_t{0});
                    event.fail = json.value("fail", std::int64_t{0});
                    event.skip = json.value("skip", std::int64_t{0});
                    event.converted = json.value("converted", std::int64_t{0});
                    event.total = json.value("total", std::int64_t{0});
                    event.error = json.value("error", std::string());
                    event.failed = !event.error.empty();
                    nlohmann::json summary;
                    for (const auto* key : {"ok", "fail", "skip", "noid", "converted"}) {
                        const auto count = json.value(key, std::int64_t{0});
                        if (count < 0 || count > 100000) throw std::runtime_error("invalid count");
                        summary[key] = count;
                    }
                    const auto inLibrary = json.value("inLibrary", std::int64_t{0});
                    if (inLibrary > 0 && inLibrary <= event.skip) summary["inLibrary"] = inLibrary;
                    summary["lyrics"] = nlohmann::json::object();
                    const auto lyrics = json.value("lyrics", nlohmann::json::object());
                    for (const auto* key : {"saved", "present", "missing", "failed", "skipped"}) {
                        const auto count = lyrics.value(key, std::int64_t{0});
                        if (count < 0 || count > 100000) throw std::runtime_error("invalid lyric count");
                        summary["lyrics"][key] = count;
                    }
                    summary["details"] = nlohmann::json::array();
                    const auto details = json.value("details", nlohmann::json::array());
                    if (!details.is_array() || details.size() > 20) throw std::runtime_error("invalid details");
                    for (const auto& detail : details) {
                        const auto title = detail.at("title").get<std::string>();
                        const auto reason = detail.at("reason").get<std::string>();
                        if (title.size() > 512 || (reason != "lyric-missing" && reason != "lyric-failed" &&
                            reason != "audio-failed" && reason != "audio-invalid" && reason != "audio-duration" &&
                            reason != "audio-quality" && reason != "audio-write" && reason != "audio-noid" &&
                            reason != "audio-resolve" && reason != "missing-ffprobe"))
                            throw std::runtime_error("invalid detail");
                        summary["details"].push_back({{"title", title}, {"reason", reason}});
                    }
                    if (json.contains("quality")) {
                        const auto& quality = json.at("quality");
                        if (!quality.is_array() || quality.size() > 8) throw std::runtime_error("invalid quality");
                        summary["quality"] = nlohmann::json::array();
                        for (const auto& item : quality) {
                            const auto format = item.at("format").get<std::string>();
                            const auto count = item.at("count").get<std::int64_t>();
                            const auto low = item.at("low").get<std::int64_t>();
                            const auto high = item.at("high").get<std::int64_t>();
                            if (format.empty() || format.size()>16 || count<1 || count>100000 ||
                                low<0 || high<low || high>100000) throw std::runtime_error("invalid quality range");
                            summary["quality"].push_back({{"format",format},{"count",count},{"low",low},{"high",high}});
                        }
                    }
                    event.summary = summary.dump();
                    Push(std::move(event));
                    finished = true;
                }
            } catch (...) {
                // A partial or unexpected line is not progress; the finished
                // event is what settles the run.
            }
        }
        if(pending.size()>kMaxLineBytes){pending.clear();discardLine=true;}
    }
}

void LxSyncRunner::Push(LxSyncEvent event) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        events_.push_back(std::move(event));
    }
    if (wake_) wake_();
}

std::deque<LxSyncEvent> LxSyncRunner::Drain() {
    std::deque<LxSyncEvent> out;
    std::lock_guard<std::mutex> lock(mutex_);
    out.swap(events_);
    return out;
}

void LxSyncRunner::Stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    HANDLE process = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        process = AsHandle(process_);
    }
    if (process && Running()) {
        TerminateProcess(process, 1);
        WaitForSingleObject(process, 2000);
    }
    if (reader_.joinable()) reader_.join();
}
} // namespace lume::platform::windows
