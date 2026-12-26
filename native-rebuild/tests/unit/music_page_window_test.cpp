#include "platform/windows/music/music_page_window.h"
#include "platform/windows/lume_window_ids.h"
#include "apps/shell/music_page_session.h"
#include "vendor/nlohmann/json.hpp"
#include <filesystem>
#include <map>
#include <objbase.h>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace lume::platform::windows;
void Check(bool condition,const char* message) { if(!condition)throw std::runtime_error(message); }
struct Files: lume::settings::IFileStore {
    std::map<std::string,std::string> data;
    bool fail=false;
    bool Read(const std::string& p,std::string& value)const override {auto i=data.find(p);if(i==data.end())return false;value=i->second;return true;}
    bool Exists(const std::string& p)const override{return data.count(p)>0;}
    bool Write(const std::string& p,const std::string& value)override{if(fail)return false;data[p]=value;return true;}
    bool Rename(const std::string& a,const std::string& b)override{if(fail||!data.count(a))return false;data[b]=data[a];data.erase(a);return true;}
    bool Remove(const std::string& p)override{data.erase(p);return true;}
};
void ComponentPreferences() {
    Files files;files.data["dock.json"]="original Dock configuration";
    const lume::shell::MusicPageSessionOptions options{"music-page.json",true,&files};
    {
        lume::shell::MusicPageSession session(GetModuleHandleW(nullptr),options,{});
        Check(session.ComponentVisible("dock"),"independent visibility defaults on");
        const auto reply=session.HandleComponentMessage(LR"({"version":1,"scope":"music-components","action":"setVisible","id":"dock","value":false})");
        Check(reply&&!session.ComponentVisible("dock"),"fullscreen visibility stored independently");
        Check(files.data["dock.json"]=="original Dock configuration","Dock preferences are never rewritten");
        Check(!session.HandleComponentMessage(LR"({"version":1,"scope":"music-components","action":"setVisible","id":"invalid","value":false})"),"unknown component rejected");
        files.fail=true;
        const auto failed=session.HandleComponentMessage(LR"({"version":1,"scope":"music-components","action":"setVisible","id":"dock","value":true})");
        Check(failed&&!session.ComponentVisible("dock"),"failed save retains last confirmed visibility");
    }
    lume::shell::MusicPageSession restored(GetModuleHandleW(nullptr),options,{});
    Check(!restored.ComponentVisible("dock"),"independent preference restores across sessions");
}
void Run() {
    Check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"initialize COM");
    MusicPageWindow window;
    const auto profile=std::filesystem::temp_directory_path()/(L"Lume-MusicPage-Test-"+std::to_wstring(GetCurrentProcessId()));
    lume::widget::Preferences persisted{};
    Check(window.Open(GetModuleHandleW(nullptr),{}, {}, {},[&](const auto& bounds){persisted=bounds;},profile.wstring()),"open music card");
    const auto original=window.Bounds();
    RECT before{};GetWindowRect(window.Handle(),&before);
    MONITORINFO monitor{sizeof(monitor)};
    Check(GetMonitorInfoW(MonitorFromWindow(window.Handle(),MONITOR_DEFAULTTONEAREST),&monitor)!=FALSE,"resolve card monitor");
    WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=lume::window_ids::DockIconsClass;
    RegisterClassW(&wc);
    const HWND dock=CreateWindowExW(WS_EX_TOOLWINDOW,wc.lpszClassName,L"Dock input fixture",WS_POPUP|WS_VISIBLE,
        monitor.rcMonitor.left+100,monitor.rcMonitor.bottom-100,300,80,nullptr,nullptr,wc.hInstance,nullptr);
    Check(dock!=nullptr,"create Dock input fixture");
    Check(window.SetDesktopFullscreen(true),"enter desktop fullscreen");
    Check(window.DesktopFullscreen(),"native state is fullscreen");
    Check(GetPropW(window.Handle(),lume::window_ids::DesktopLyricsProp)==reinterpret_cast<HANDLE>(1),"fullscreen exposes enabled Dock policy");
    RECT fullscreen{};GetWindowRect(window.Handle(),&fullscreen);
    Check(EqualRect(&fullscreen,&monitor.rcMonitor)!=FALSE,"fills physical monitor including high-DPI bounds");
    Check(GetPropW(window.Handle(),lume::window_ids::DesktopBottomProp)!=nullptr,"lyrics remain in bottom desktop band");
    Check(!(GetWindowLongPtrW(window.Handle(),GWL_EXSTYLE)&WS_EX_TOPMOST),"desktop lyrics never become topmost");
    const HRGN region=CreateRectRgn(0,0,0,0);
    Check(GetWindowRgn(window.Handle(),region)!=ERROR,"fullscreen has real input exclusion region");
    Check(!PtInRegion(region,150,monitor.rcMonitor.bottom-monitor.rcMonitor.top-60),"WebView cannot intercept Dock input");
    SetWindowPos(dock,nullptr,monitor.rcMonitor.left+500,monitor.rcMonitor.bottom-100,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
    SendMessageW(window.Handle(),WM_TIMER,0x6e7,0);GetWindowRgn(window.Handle(),region);
    Check(PtInRegion(region,150,monitor.rcMonitor.bottom-monitor.rcMonitor.top-60)&&
        !PtInRegion(region,550,monitor.rcMonitor.bottom-monitor.rcMonitor.top-60),"Dock movement updates exclusion without leaving stale holes");
    DeleteObject(region);
    const auto remembered=window.Bounds();
    Check(remembered.x==original.x&&remembered.y==original.y&&remembered.width==original.width&&remembered.height==original.height,
          "fullscreen dimensions never overwrite card geometry");
    MINMAXINFO limits{};SendMessageW(window.Handle(),WM_GETMINMAXINFO,0,reinterpret_cast<LPARAM>(&limits));
    Check(limits.ptMaxTrackSize.x==monitor.rcMonitor.right-monitor.rcMonitor.left,"fullscreen bypasses card width limit");
    SendMessageW(window.Handle(),WM_DISPLAYCHANGE,0,0);
    Check(window.SetDesktopFullscreen(false),"restore card");
    RECT restored{};GetWindowRect(window.Handle(),&restored);
    Check(EqualRect(&restored,&before)!=FALSE,"restore exact original card bounds");
    Check(!GetPropW(window.Handle(),lume::window_ids::DesktopBottomProp),"restore ordinary widget band");
    Check(!GetPropW(window.Handle(),lume::window_ids::DesktopLyricsProp),"card leaves normal Dock behavior unchanged");
    window.SetFloating(true);
    Check(window.Floating() && (GetWindowLongPtrW(window.Handle(),GWL_EXSTYLE)&WS_EX_TOPMOST),"floating card stays on top without MV");
    Check(window.SetDesktopFullscreen(true),"float to desktop lyrics");
    Check(!(GetWindowLongPtrW(window.Handle(),GWL_EXSTYLE)&WS_EX_TOPMOST),"fullscreen cannot cover applications");
    Check(window.SetDesktopFullscreen(false),"restore floating card");
    Check(window.Floating() && (GetWindowLongPtrW(window.Handle(),GWL_EXSTYLE)&WS_EX_TOPMOST),"restoring the card restores topmost");
    window.SetFloating(false);
    Check(!window.Floating() && !(GetWindowLongPtrW(window.Handle(),GWL_EXSTYLE)&WS_EX_TOPMOST),"return to desktop band");
    Check(window.SetDesktopFullscreen(true),"enter fullscreen again");
    SendMessageW(window.Handle(),WM_CLOSE,0,0);
    Check(persisted.width==original.width&&persisted.height==original.height,"closing fullscreen saves the card size");
    window.Close();CoUninitialize();
    DestroyWindow(dock);
}
int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name=L"LumeMusicPageTest-"+std::to_wstring(GetCurrentProcessId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if(!desktop)return 1;
    std::exception_ptr failure;
    std::thread thread([&]{try{Check(SetThreadDesktop(desktop)!=FALSE,"bind isolated desktop");ComponentPreferences();Run();}catch(...){failure=std::current_exception();}});
    thread.join();CloseDesktop(desktop);
    if(failure){try{std::rethrow_exception(failure);}catch(const std::exception& e){std::cerr<<e.what()<<'\n';}return 1;}
    std::cout<<"desktop fullscreen geometry and restoration passed\n";
}
