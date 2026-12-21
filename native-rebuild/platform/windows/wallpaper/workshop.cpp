#include "platform/windows/wallpaper/workshop.h"
#include "core/wallpaper/catalog.h"
#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>

namespace lume::platform::windows::wallpaper {
namespace fs = std::filesystem;
namespace {
std::string Lower(std::string value) {
    for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
bool Plain(const fs::path& file, bool directory) {
    const auto flags = GetFileAttributesW(file.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT) &&
        !!(flags & FILE_ATTRIBUTE_DIRECTORY) == directory;
}
// Reject drive-relative paths, network shares, alternate streams and junctions.
bool Inside(const fs::path& folder, const fs::path& file) {
    if (file.empty() || file.has_root_path() || !Plain(folder,true)) return false;
    auto path = folder;
    for (const auto& part : file) {
        const auto& name = part.native();
        if (name.empty() || name.back() == L'.' || name.back() == L' ' || name.find(L':') != name.npos ||
            name.find(L'\0') != name.npos) return false;
        path /= part;
        if (!Plain(path, path != folder/file)) return false;
    }
    return true;
}
std::string ReadMetadata(const fs::path& path) {
    std::error_code ec;
    const auto bytes = fs::file_size(path,ec);
    if (ec || !bytes || bytes > 2*1024*1024) return {};
    std::string data(static_cast<std::size_t>(bytes),'\0');
    std::ifstream input(path,std::ios::binary);
    if (!input.read(data.data(),static_cast<std::streamsize>(data.size()))) return {};
    return data;
}
// Every Steam library root: the configured Steam folder plus libraryfolders.vdf.
std::vector<fs::path> SteamLibraries(const fs::path& steam) {
    auto root = steam;
    if (root.empty()) {
        wchar_t path[4096]{};
        DWORD bytes = sizeof(path);
        if (RegGetValueW(HKEY_CURRENT_USER,L"Software\\Valve\\Steam",L"SteamPath",RRF_RT_REG_SZ,nullptr,path,&bytes)!=ERROR_SUCCESS) {
            bytes = sizeof(path);
            if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\WOW6432Node\\Valve\\Steam",L"InstallPath",
                             RRF_RT_REG_SZ,nullptr,path,&bytes)!=ERROR_SUCCESS) return {};
        }
        root = path;
    }
    std::vector<fs::path> libraries;
    const auto add = [&](const fs::path& library) {
        if (!library.is_absolute() || library.root_name().wstring().size()!=2 ||
            GetDriveTypeW(library.root_path().c_str())!=DRIVE_FIXED) return;
        auto path = fs::path(library).make_preferred();
        if (std::find(libraries.begin(),libraries.end(),path)==libraries.end()) libraries.push_back(path);
    };
    add(root);
    const auto config = ReadMetadata(root/L"steamapps/libraryfolders.vdf");
    std::size_t pos = 0;
    while ((pos=config.find("\"path\"",pos))!=std::string::npos) {
        pos += 6;
        const auto start=config.find_first_not_of(" \t",pos);
        if (start==std::string::npos || config[start]!='"') continue;
        const auto end=config.find_first_of("\"\r\n",start+1);
        if (end==std::string::npos || config[end]!='"') continue;
        std::string value;
        for (auto i=start+1;i<end;++i) {
            if (config[i]=='\\' && config[i+1]=='\\') ++i;
            value += config[i];
        }
        pos=end+1;
        try { add(fs::u8path(value)); } catch (const std::exception&) {}
    }
    return libraries;
}
bool LoadProject(const fs::path& folder, WorkshopProject& result) {
    if (!Inside(folder,L"project.json")) return false;
    const auto doc = nlohmann::json::parse(ReadMetadata(folder/L"project.json"),nullptr,false);
    if (!doc.is_object()) return false;
    const auto type = Lower(doc.value("type",""));
    if (type != "video" && type != "scene" && type != "web") return false;
    result.folder = folder;
    result.type = type;
    if (type == "video") {
        result.file = fs::u8path(doc.value("file","")).lexically_normal();
        static const std::set<std::string> video{".mp4",".webm",".mov",".m4v",".mkv",".avi"};
        if (!video.count(Lower(result.file.extension().u8string())) || !result.Available()) return false;
        std::error_code ec;
        result.bytes = fs::file_size(folder/result.file,ec);
        if (ec || !result.bytes) return false;
    } else if (type == "scene") {
        // A scene's "file" (scene.json) lives inside scene.pkg, and Wallpaper
        // Engine only accepts the compiled package path from its command line.
        std::error_code ec;
        for (fs::directory_iterator it(folder,ec),end; !ec && it!=end; it.increment(ec)) {
            if (!it->is_regular_file(ec) || Lower(it->path().extension().u8string())!=".pkg") continue;
            result.file = it->path().filename();
            break;
        }
        if (result.file.empty()) result.file = L"project.json";
        if (!result.Available()) return false;
    } else {
        const auto entry = fs::u8path(doc.value("file","")).lexically_normal();
        result.file = !entry.empty() && Inside(folder,entry) ? entry : fs::path(L"project.json");
        if (!result.Available()) return false;
    }
    result.title = doc.value("title","");
    if (result.title.empty() || result.title.size()>1024) {
        result.title = type == "video" ? result.file.stem().u8string() : folder.filename().u8string();
    }
    if (doc.contains("preview") && doc["preview"].is_string()) {
        const auto preview = fs::u8path(doc["preview"].get<std::string>()).lexically_normal();
        static const std::set<std::string> images{".jpg",".jpeg",".png",".webp",".gif",".bmp"};
        if (images.count(Lower(preview.extension().u8string())) && Inside(folder,preview)) result.cover = preview;
    }
    return true;
}
std::filesystem::path WallpaperEngineExecutable() {
    for (const auto& library : SteamLibraries({})) {
        const auto base = library/L"steamapps/common/wallpaper_engine";
        for (const auto* name : {L"wallpaper64.exe", L"wallpaper32.exe"}) {
            const auto executable = (base/name).make_preferred();
            if (Plain(executable,false)) return executable;
        }
    }
    return {};
}
bool RunningWallpaperEngine() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{sizeof(entry)};
    bool running = false;
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szExeFile, L"wallpaper64.exe") == 0 || _wcsicmp(entry.szExeFile, L"wallpaper32.exe") == 0) {
            running = true;
            break;
        }
    }
    CloseHandle(snapshot);
    return running;
}
}
std::vector<fs::path> SteamWorkshopRoots(const fs::path& steam) {
    std::vector<fs::path> roots;
    for (const auto& library : SteamLibraries(steam)) {
        auto path = (library/L"steamapps/workshop/content/431960").make_preferred();
        if (Plain(path,true) && std::find(roots.begin(),roots.end(),path)==roots.end()) roots.push_back(path);
    }
    return roots;
}
WorkshopIndex ScanWorkshop(const std::vector<fs::path>& roots,const std::atomic<bool>& stop) {
    WorkshopIndex index;
    for (const auto& root : roots) {
        std::error_code ec;
        for (fs::directory_iterator it(root,fs::directory_options::skip_permission_denied,ec),end;
             !ec && it!=end && !stop;it.increment(ec)) {
            if (index.projects.size()>=lume::wallpaper::kMaxLibraryItems) return index;
            const auto& folder=it->path();
            const auto number=folder.filename().wstring();
            if (number.empty() || number.size()>20 || number.find_first_not_of(L"0123456789")!=number.npos) continue;
            try {
                WorkshopProject project;
                if (LoadProject(folder,project)) {
                    index.projects.emplace("we-"+folder.filename().u8string(),std::move(project));
                    continue;
                }
            } catch (const std::exception&) { /* Steam may be updating this project. */ }
            ++index.skipped;
        }
    }
    return index;
}
bool WorkshopProject::Available() const { return Inside(folder,file); }
WallpaperMediaSource WorkshopProject::Source(bool poster) const {
    const auto& relative=poster?cover:(Video()?file:fs::path{});
    if (!Inside(folder,relative)) return {};
    std::error_code ec;
    const auto size=fs::file_size(folder/relative,ec);
    if (ec || !size || (poster && size>32*1024*1024)) return {};
    WallpaperMediaSource source;
    source.bytes=size;
    source.extension=Lower(relative.extension().u8string()).substr(1);
    const auto& ext=source.extension;
    source.contentType=poster ? "image/"+(ext=="jpg"?"jpeg":ext) :
        ext=="webm"?"video/webm":ext=="mkv"?"video/x-matroska":"video/mp4";
    // Lazy reads keep idle covers from locking Steam files. Share no paths
    // with WebView; its only input is a random, revocable loopback URL.
    source.read=[root=folder,file=relative,size](std::uint64_t offset,char* dst,std::size_t capacity,std::size_t& read) {
        read=0;
        if (offset>=size || !Inside(root,file)) return false;
        std::ifstream stream(root/file,std::ios::binary);
        stream.seekg(static_cast<std::streamoff>(offset));
        stream.read(dst,static_cast<std::streamsize>(std::min<std::uint64_t>(capacity,size-offset)));
        read=static_cast<std::size_t>(stream.gcount());
        return read!=0;
    };
    return source;
}
bool OpenInWallpaperEngine(const WorkshopProject& project, std::string& error) {
    if (!project.Available()) { error = "WALLPAPER_WORKSHOP_MISSING"; return false; }
    const auto executable = WallpaperEngineExecutable();
    if (executable.empty()) { error = "WALLPAPER_ENGINE_MISSING"; return false; }
    if (!RunningWallpaperEngine()) {
        const auto started = ShellExecuteW(nullptr,L"open",executable.c_str(),nullptr,nullptr,SW_SHOWMINNOACTIVE);
        if (reinterpret_cast<INT_PTR>(started) <= 32) { error = "WALLPAPER_ENGINE_UNAVAILABLE"; return false; }
        for (int attempt = 0; attempt < 80 && !RunningWallpaperEngine(); ++attempt) Sleep(100);
        if (!RunningWallpaperEngine()) { error = "WALLPAPER_ENGINE_UNAVAILABLE"; return false; }
        // The engine registers its command interface shortly after the process starts.
        Sleep(1500);
    }
    const auto file = (project.folder/project.file).wstring();
    const auto arguments = L"-control openWallpaper -file \"" + file + L"\"";
    const auto result = ShellExecuteW(nullptr,L"open",executable.c_str(),arguments.c_str(),nullptr,SW_HIDE);
    if (reinterpret_cast<INT_PTR>(result) <= 32) { error = "WALLPAPER_ENGINE_UNAVAILABLE"; return false; }
    return true;
}
}
