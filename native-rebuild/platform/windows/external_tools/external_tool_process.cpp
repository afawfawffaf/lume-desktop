#include "platform/windows/external_tools/external_tool_process.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/local_settings_file_store.h"
#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <filesystem>
#include <vector>

namespace lume::platform::windows {
// Defined below; the configuration reader above the definition needs it.
bool ExternalToolInstalled(const std::wstring& executable);
namespace {
using diag::Log;
using external_tools::Error;
using external_tools::Result;

bool RegularFile(const std::wstring& path) {
    if (path.empty()) return false;
    std::error_code error;
    return std::filesystem::is_regular_file(path, error);
}

bool HasExpectedName(const std::wstring& path) {
    const auto name = std::filesystem::path(path).filename().wstring();
    if (name.size() <= 4) return false;
    if (_wcsicmp(name.c_str() + name.size() - 4, L".exe") != 0) return false;
    return _wcsnicmp(name.c_str(), L"SnowAir", 7) == 0;
}

// A directory only counts as installed when it still holds the executable; an
// uninstall that left the folder behind must not read as available.
std::wstring Probe(const std::wstring& directory, const wchar_t* name) {
    if (directory.empty()) return {};
    auto candidate = std::filesystem::path(directory) / name;
    return RegularFile(candidate.wstring()) ? candidate.wstring() : std::wstring{};
}

std::wstring EnvironmentPath(const wchar_t* variable) {
    wchar_t buffer[32768]{};
    const auto length = GetEnvironmentVariableW(variable, buffer, 32768);
    return length && length < 32768 ? std::wstring(buffer) : std::wstring{};
}

// One candidate per edition name, in the order they should win.
std::wstring ProbeAll(const std::wstring& directory) {
    for (const wchar_t* name : {L"SnowAir.exe", L"SnowAir-Lite.exe"}) {
        if (const auto found = Probe(directory, name); !found.empty()) return found;
    }
    return {};
}

// A path the user set explicitly, stored beside the other Lume preferences.
// Reading it is best effort: a missing or malformed file just means "not
// configured", never a startup failure.
std::wstring ConfiguredExternalTool() {
    const auto root = GetUserDataRootPath();
    if (root.empty()) return {};
    std::string text;
    const LocalSettingsFileStore store;
    if (!store.ReadBounded((std::filesystem::path(root) / L"external-tools.json").u8string(), 16384, text)) return {};
    const auto value = nlohmann::json::parse(text, nullptr, false);
    if (!value.is_object()) return {};
    const auto found = value.find("snowAir");
    if (found == value.end() || !found->is_string()) return {};
    const auto utf8 = found->get<std::string>();
    if (utf8.empty() || utf8.size() > 4096) return {};
    // Only an existing, correctly named file counts; a stale path falls through
    // to the normal discovery order instead of blocking it.
    std::wstring wide;
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (length <= 0) return {};
    wide.resize(static_cast<std::size_t>(length));
    if (!MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), wide.data(), length)) return {};
    return ExternalToolInstalled(wide) ? wide : std::wstring{};
}
}  // namespace

std::wstring DiscoverExternalTool(external_tools::Tool tool, const std::wstring& applicationDirectory) {
    if (tool != external_tools::Tool::SnowAir) return {};
    // An explicit user choice always wins, so a portable copy can live anywhere
    // (the Documents folder is a common place to drop one).
    if (const auto configured = ConfiguredExternalTool(); !configured.empty()) return configured;
    // A portable copy shipped beside Lume wins, matching how Lume finds mpv.
    if (const auto found = ProbeAll(applicationDirectory); !found.empty()) return found;
    // The official installer's per-user location, then a machine-wide install.
    if (const auto local = EnvironmentPath(L"LOCALAPPDATA"); !local.empty()) {
        if (const auto found = ProbeAll(local + L"\\Programs\\SnowAir"); !found.empty()) return found;
    }
    if (const auto programFiles = EnvironmentPath(L"ProgramFiles"); !programFiles.empty()) {
        if (const auto found = ProbeAll(programFiles + L"\\SnowAir"); !found.empty()) return found;
    }
    return {};
}

bool ExternalToolInstalled(const std::wstring& executable) {
    return RegularFile(executable) && HasExpectedName(executable);
}

external_tools::OutputLocations ExternalToolOutputLocations() {
    external_tools::OutputLocations locations;
    // The tool writes captures under Pictures and recordings under Videos,
    // each in its own "SnowAir" subfolder. Resolve both from the shell so a
    // relocated Pictures library is followed instead of guessing.
    const auto known = [](REFKNOWNFOLDERID id) {
        PWSTR raw = nullptr;
        if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) || !raw) return std::wstring{};
        std::wstring value(raw);
        CoTaskMemFree(raw);
        if (value.empty()) return std::wstring{};
        return (std::filesystem::path(value) / L"SnowAir").wstring();
    };
    locations.captures = known(FOLDERID_Pictures);
    locations.recordings = known(FOLDERID_Videos);
    return locations;
}

bool OpenExternalToolDirectory(const std::wstring& directory) {
    if (directory.empty() || !std::filesystem::path(directory).is_absolute()) return false;
    std::error_code error;
    // The tool only creates the folder once it saves something. Create it first
    // so "open" works on a fresh install instead of failing silently.
    std::filesystem::create_directories(directory, error);
    // Let Explorer do the open, as the organizer does: it keeps the directory
    // window behaving like the user double-clicked it.
    const std::wstring arguments = L"\"" + directory + L"\"";
    const auto result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL));
    return result > 32;
}

struct ExternalToolProcess::Impl {
    explicit Impl(const std::atomic_bool& value) : cancel(value) {}

    Result Run(const external_tools::Request& request) {
        Result result;
        if (request.executable.empty()) { result.error = Error::NotConfigured; return result; }
        if (!ExternalToolInstalled(request.executable)) {
            result.error = Error::MissingExecutable;
            return result;
        }
        // One launch at a time: a second concurrent session would fight the
        // first for the screen and for the tool's own clipboard state.
        if (process) { result.error = Error::Busy; return result; }
        if (cancel) { result.error = Error::Cancelled; return result; }

        auto command = external_tools::BuildCommandLine(request);
        std::vector<wchar_t> buffer(command.begin(), command.end());
        buffer.push_back(L'\0');
        const auto directory = request.workingDirectory.empty()
            ? std::filesystem::path(request.executable).parent_path().wstring()
            : request.workingDirectory;

        // Kill-on-close containment: if Lume exits without stopping the child,
        // the kernel tears it down instead of leaving an orphan capturing the
        // screen. The child joins the job inside CreateProcess, so there is no
        // window between creation and assignment.
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) { result.error = Error::Launch; return result; }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            Close();
            result.error = Error::Launch;
            return result;
        }
        SIZE_T attributeBytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
        if (!attributeBytes) { Close(); result.error = Error::Launch; return result; }
        std::vector<unsigned char> storage(attributeBytes);
        const auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attributeBytes)) {
            Close(); result.error = Error::Launch; return result;
        }
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                       &job, sizeof(job), nullptr, nullptr)) {
            DeleteProcThreadAttributeList(attributes);
            Close();
            result.error = Error::Launch;
            return result;
        }
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
        // The tool draws its own windows; the console window must stay hidden.
        startup.StartupInfo.wShowWindow = SW_HIDE;
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION created{};
        const bool started = CreateProcessW(request.executable.c_str(), buffer.data(),
            nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
            nullptr, directory.empty() ? nullptr : directory.c_str(),
            &startup.StartupInfo, &created) != FALSE;
        DeleteProcThreadAttributeList(attributes);
        if (!started) {
            Close();
            Log("external-tool", "launch failed, error " + std::to_string(GetLastError()));
            result.error = Error::Launch;
            return result;
        }
        process = created.hProcess;
        const bool resumed = ResumeThread(created.hThread) != static_cast<DWORD>(-1);
        CloseHandle(created.hThread);
        if (!resumed) {
            Close();
            result.error = Error::Launch;
            return result;
        }
        Log("external-tool", "started " + std::string(external_tools::ModeName(request.mode)) +
            ", pid " + std::to_string(created.dwProcessId));

        // Wait in slices so cancellation and shutdown are observed promptly
        // instead of blocking for the whole deadline.
        const auto deadline = GetTickCount64() + request.timeoutMs;
        bool stopped = false;
        for (;;) {
            if (WaitForSingleObject(process, 50) == WAIT_OBJECT_0) break;
            if (cancel || stopRequested) { stopped = true; break; }
            if (GetTickCount64() >= deadline) { stopped = true; result.error = Error::TimedOut; break; }
        }
        if (stopped) {
            // Terminate the whole job, not just the root: the tool may have
            // spawned encoders or an OCR helper that would otherwise survive.
            TerminateJobObject(job, ERROR_TIMEOUT);
            WaitForSingleObject(process, 3000);
        }
        DWORD code = 0;
        const bool known = GetExitCodeProcess(process, &code) != FALSE;
        result.exitCode = known ? code : 0;
        // Only a self-exit counts as completed; a terminated child reports its
        // exit code as 0 on some paths and must not read as success.
        result.completed = !stopped && known && code == 0;
        if (!stopped && !result.completed) result.error = Error::ExitedNonZero;
        if (stopped && result.error == Error::None) result.error = Error::Cancelled;
        Log("external-tool", std::string("finished, code ") + std::to_string(result.exitCode) +
            (stopped ? " (stopped)" : ""));
        Close();
        return result;
    }

    void Close() {
        if (process) { CloseHandle(process); process = nullptr; }
        if (job) { CloseHandle(job); job = nullptr; }
    }

    const std::atomic_bool& cancel;
    HANDLE process = nullptr;
    HANDLE job = nullptr;
    std::atomic_bool stopRequested{false};
};

ExternalToolProcess::ExternalToolProcess(const std::atomic_bool& cancel)
    : impl_(std::make_unique<Impl>(cancel)) {}
ExternalToolProcess::~ExternalToolProcess() = default;
external_tools::Result ExternalToolProcess::Run(const external_tools::Request& request) { return impl_->Run(request); }
bool ExternalToolProcess::Running() const { return impl_->process != nullptr; }
void ExternalToolProcess::RequestStop() { impl_->stopRequested = true; }

}  // namespace lume::platform::windows
