#include "platform/windows/organizer/organizer_icon_protocol.h"
#include "platform/windows/organizer/shell_open.h"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <wincodec.h>
#include <cwchar>
#include <string>
#include <vector>
#include <appmodel.h>
#include <string_view>
#include <thread>
#include <tlhelp32.h>

namespace {
using namespace lume::platform::windows::organizer_icon_ipc;
template<class T>struct Com {
    T* value=nullptr;
    ~Com(){if(value)value->Release();}
    T** Put(){return &value;}
    T* operator->()const{return value;}
};
struct Icon {HICON value=nullptr;~Icon(){if(value)DestroyIcon(value);}};
struct Bitmap {HBITMAP value=nullptr;~Bitmap(){if(value)DeleteObject(value);}};
HANDLE Inherited(const wchar_t* argument) {
    if(!argument||!*argument)return nullptr;
    for(auto* p=argument;*p;++p)if(*p<L'0'||*p>L'9')return nullptr;
    wchar_t* end=nullptr;
    const auto value=wcstoull(argument,&end,10);
    if(!end||*end||!value||value>UINTPTR_MAX)return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
}
bool CopyPixels(IWICImagingFactory* factory,IWICBitmapSource* source,Message& message) {
    Com<IWICFormatConverter> converted;
    UINT width=0,height=0;
    if(FAILED(source->GetSize(&width,&height))||!width||!height||width>MaxSide||height>MaxSide||
       FAILED(factory->CreateFormatConverter(converted.Put()))||
       FAILED(converted->Initialize(source,GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||
       FAILED(converted->CopyPixels(nullptr,width*4,width*height*4,
            reinterpret_cast<BYTE*>(message.pixels))))return false;
    bool visible=false;
    for(std::size_t i=0;i<static_cast<std::size_t>(width)*height;++i) {
        const auto color=message.pixels[i],alpha=color>>24;
        if(((color>>16)&255)>alpha||((color>>8)&255)>alpha||(color&255)>alpha)return false;
        visible=visible||alpha!=0;
    }
    if(!visible)return false;
    message.width=width;message.height=height;return true;
}
bool ShellImage(IWICImagingFactory* factory,const wchar_t* path,Message& message) {
#ifdef LUME_ICON_TEST_FIXTURE
    // Exercise the native resource/target fallbacks without changing Shell
    // registrations or the user's shortcuts.
    if(std::wstring_view(path).find(L"shell-unavailable")!=std::wstring_view::npos)return false;
#endif
    Com<IShellItemImageFactory> image;Com<IWICBitmap> source;Bitmap bitmap;
    const auto attributes=GetFileAttributesW(path);
    const bool folder=attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY);
    const auto flags=folder?SIIGBF_RESIZETOFIT:SIIGBF_ICONONLY;
    // Match the original organizer: the shell item owns custom shortcut icon
    // indexes and folder artwork. SHGFI_ICON bakes in a shortcut arrow and
    // returns the system large-icon metric, which is too small for 44 DIP.
    if(FAILED(SHCreateItemFromParsingName(path,nullptr,IID_PPV_ARGS(image.Put())))||
        FAILED(image->GetImage({static_cast<LONG>(message.requestedSide),
            static_cast<LONG>(message.requestedSide)},flags,&bitmap.value))||!bitmap.value)return false;
    if(SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap.value,nullptr,
        WICBitmapUsePremultipliedAlpha,source.Put()))&&CopyPixels(factory,source.value,message))return true;
    // Some folder thumbnail providers return straight-alpha pixels. Keep the
    // usual Shell icon bytes unchanged, but normalize that representation
    // when the premultiplied validation fails.
    Com<IWICBitmap> straightAlpha;
    return SUCCEEDED(factory->CreateBitmapFromHBITMAP(bitmap.value,nullptr,
        WICBitmapUseAlpha,straightAlpha.Put()))&&CopyPixels(factory,straightAlpha.value,message);
}
bool ResourceIcon(IWICImagingFactory* factory,const wchar_t* path,int index,Message& message) {
    wchar_t expanded[MaxPath]{};
    const auto length=ExpandEnvironmentStringsW(path,expanded,static_cast<DWORD>(MaxPath));
    if(!length||length>MaxPath)return false;
    Icon icon;Com<IWICBitmap> source;
    return SUCCEEDED(SHDefExtractIconW(expanded,index,0,&icon.value,nullptr,message.requestedSide))&&icon.value&&
        SUCCEEDED(factory->CreateBitmapFromHICON(icon.value,source.Put()))&&
        CopyPixels(factory,source.value,message);
}
// The EXE may have no resources or return a generic Shell icon. Let AppsFolder
// select the registered package artwork at the requested size before trying it.
struct PackageLookup {
    const wchar_t* path;
    std::wstring appId;
};
BOOL CALLBACK FindPackageWindow(HWND window, LPARAM data) {
    auto& lookup=*reinterpret_cast<PackageLookup*>(data);
    DWORD pid=0;
    GetWindowThreadProcessId(window,&pid);
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!process)return TRUE;
    wchar_t path[MaxPath],id[256];
    DWORD size=static_cast<DWORD>(MaxPath);
    UINT32 length=256;
    const bool match=QueryFullProcessImageNameW(process,0,path,&size)&&
        !_wcsicmp(path,lookup.path)&&GetApplicationUserModelId(process,&length,id)==ERROR_SUCCESS&&
        wcschr(id,L'!');
    CloseHandle(process);
    if(match)lookup.appId=id;
    return !match;
}
// Resolve a packaged app's registered Application User Model IDs without needing
// one of its windows to be open. Pinned Store apps are often extracted before
// they start, so window-based lookup alone returns the executable's generic icon.
std::vector<std::wstring> PackageAumids(const wchar_t* path) {
    std::vector<std::wstring> ids;
    const int marker = FindStringOrdinal(FIND_FROMSTART, path, -1, L"\\WindowsApps\\", -1, TRUE);
    if (marker < 0) return ids;
    const wchar_t* begin = path + marker + static_cast<int>(wcslen(L"\\WindowsApps\\"));
    const wchar_t* end = wcschr(begin, L'\\');
    if (!end || end == begin || end - begin > 256) return ids;
    const std::wstring full(begin, end - begin);
    UINT32 familyLength = 0;
    if (PackageFamilyNameFromFullName(full.c_str(), &familyLength, nullptr) != ERROR_INSUFFICIENT_BUFFER ||
        familyLength == 0 || familyLength > 256) return ids;
    std::wstring family(familyLength, L'\0');
    if (PackageFamilyNameFromFullName(full.c_str(), &familyLength, &family[0]) != ERROR_SUCCESS) return ids;
    // The API reports its buffer size including the terminator. std::wstring
    // keeps that NUL, so trim it before appending the application id; otherwise
    // the suffix hides after an embedded NUL and AppsFolder never sees "!App".
    family.resize(wcslen(family.c_str()));
    ids.push_back(family + L"!App");
    PACKAGE_INFO_REFERENCE reference = nullptr;
    if (OpenPackageInfoByFullName(full.c_str(), 0, &reference) != ERROR_SUCCESS) return ids;
    UINT32 bytes = 0, count = 0;
    GetPackageApplicationIds(reference, &bytes, nullptr, &count);
    if (bytes && bytes % sizeof(wchar_t) == 0 && bytes < 64 * 1024) {
        std::vector<BYTE> buffer(bytes);
        if (GetPackageApplicationIds(reference, &bytes, buffer.data(), &count) == ERROR_SUCCESS) {
            const auto* text = reinterpret_cast<const wchar_t*>(buffer.data());
            const std::size_t total = bytes / sizeof(wchar_t);
            for (std::size_t offset = 0; offset + family.size() + 2 <= total; ++offset) {
                if (wcsncmp(text + offset, family.c_str(), family.size()) != 0 ||
                    text[offset + family.size()] != L'!') continue;
                std::size_t length = 0;
                while (offset + length < total && text[offset + length]) ++length;
                if (length) {
                    std::wstring id(text + offset, length);
                    if (id != family + L"!App") ids.push_back(std::move(id));
                }
                offset += length;
            }
        }
    }
    ClosePackageInfo(reference);
    return ids;
}
bool Extract(Message& message) {
    Com<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.Put()))))return false;

    const auto* extension=wcsrchr(message.path,L'.');
    if(extension&&!_wcsicmp(extension,L".exe")&&
       FindStringOrdinal(FIND_FROMSTART,message.path,-1,L"\\WindowsApps\\",-1,TRUE)>=0) {
        PackageLookup lookup{message.path,{}};
        EnumWindows(FindPackageWindow,reinterpret_cast<LPARAM>(&lookup));
        auto ids=PackageAumids(message.path);
        if(!lookup.appId.empty()) ids.insert(ids.begin(),lookup.appId);
        for(const auto& id:ids)
            if(ShellImage(factory.value,(L"shell:AppsFolder\\"+id).c_str(),message))return true;
    }
    if(ShellImage(factory.value,message.path,message))return true;
    if(extension&&_wcsicmp(extension,L".lnk")==0) {
        Com<IShellLinkW> shortcut;Com<IPersistFile> file;
        if(FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(shortcut.Put())))||
           FAILED(shortcut->QueryInterface(IID_PPV_ARGS(file.Put())))||
           FAILED(file->Load(message.path,STGM_READ)))return false;
        wchar_t path[MaxPath]{};int index=0;
        if(SUCCEEDED(shortcut->GetIconLocation(path,static_cast<int>(MaxPath),&index))&&*path&&
            ResourceIcon(factory.value,path,index,message))return true;
        if(SUCCEEDED(shortcut->GetPath(path,static_cast<int>(MaxPath),nullptr,SLGP_RAWPATH))&&*path)
            return ShellImage(factory.value,path,message)||ResourceIcon(factory.value,path,0,message);
        return false;
    }
    return ResourceIcon(factory.value,message.path,0,message);
}
struct WindowQuery { DWORD process; bool visible; };
bool OwnsVisibleWindow() {
    WindowQuery query{GetCurrentProcessId(),false};
    EnumWindows([](HWND window,LPARAM data) -> BOOL {
        auto& query=*reinterpret_cast<WindowQuery*>(data);
        DWORD process=0;
        GetWindowThreadProcessId(window,&process);
        if(process!=query.process||!IsWindowVisible(window))return TRUE;
        query.visible=true;
        return FALSE;
    },reinterpret_cast<LPARAM>(&query));
    return query.visible;
}
// A one-shot --open helper may legitimately wait for the user: UAC runs in
// consent.exe on the secure desktop (the helper owns no window while it waits),
// while "Open with" style prompts are windows of the helper itself.
bool InteractivePromptActive() {
    const HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snapshot!=INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry{sizeof(entry)};
        bool consent=false;
        for(BOOL ok=Process32FirstW(snapshot,&entry);ok;ok=Process32NextW(snapshot,&entry))
            if(_wcsicmp(entry.szExeFile,L"consent.exe")==0){consent=true;break;}
        CloseHandle(snapshot);
        if(consent)return true;
    }
    return OwnsVisibleWindow();
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR,int) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    int count=0;auto** args=CommandLineToArgvW(GetCommandLineW(),&count);
    if(args&&count==3&&_wcsicmp(args[1],L"--open")==0) {
        // Hand the foreground right on to whatever the shell starts.
        AllowSetForegroundWindow(ASFW_ANY);
        // ShellExecuteEx can wait indefinitely on a DDE conversation when the
        // target app is busy. The launcher keeps no handle to this one-shot
        // helper, so bound its lifetime instead of leaving a resident process
        // behind after every click that does not return.
        try {
            std::thread([] {
                for(;;) {
                    Sleep(30'000);
                    if(!InteractivePromptActive())ExitProcess(0);
                }
            }).detach();
        } catch(...) {}
        const auto opened=lume::platform::windows::OpenShellTarget(args[2]);
        LocalFree(args);return opened?0:10;
    }
    if(!args||count!=5){if(args)LocalFree(args);return 2;}
    const HANDLE mapping=Inherited(args[1]),request=Inherited(args[2]),
        reply=Inherited(args[3]),quit=Inherited(args[4]);
    LocalFree(args);
    if(!mapping||!request||!reply||!quit)return 2;
    auto* message=static_cast<Message*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Message)));
    if(!message)return 3;
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))){UnmapViewOfFile(message);return 4;}
    int result=0;const HANDLE waits[]{quit,request};
    for(;;) {
        const auto status=WaitForMultipleObjects(2,waits,FALSE,INFINITE);
        if(status==WAIT_OBJECT_0)break;
        if(status!=WAIT_OBJECT_0+1){result=5;break;}
        if(message->magic!=Magic||message->version!=Version||message->pathLength<3||
           message->pathLength>=MaxPath||message->path[message->pathLength]!=L'\0'||
           !message->requestedSide||message->requestedSide>MaxSide||
           wcslen(message->path)!=message->pathLength){result=6;break;}
#ifdef LUME_ICON_TEST_FIXTURE
        // Compiled only into the disposable fault-injection fixture.
        const std::wstring_view path(message->path);
        if(path==L"C:\\blocked")Sleep(INFINITE);
        if(path==L"C:\\crash"){result=7;break;}
        if(path==L"C:\\malformed"){
            message->width=MaxSide+1;message->height=1;message->result=Result::Ready;
            SetEvent(reply);continue;
        }
#endif
        message->result=Extract(*message)?Result::Ready:Result::Missing;
        if(!SetEvent(reply)){result=8;break;}
    }
    CoUninitialize();UnmapViewOfFile(message);
    CloseHandle(mapping);CloseHandle(request);CloseHandle(reply);CloseHandle(quit);
    return result;
}
