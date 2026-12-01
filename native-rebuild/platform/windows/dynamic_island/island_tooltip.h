#pragma once
#include "platform/windows/widget_ui/direct_write_tooltip.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <commctrl.h>
#include <array>
#include <cmath>
#include <string>

namespace lume::platform::windows {
// 系统负责悬停延时；仅在文字或命中范围变化时更新，动画帧不重复创建窗口。
class IslandTooltip final {
public:
    ~IslandTooltip(){Stop();}
    void Update(HWND owner,unsigned dpi,std::size_t slot,const std::wstring& text,WidgetRect bounds){
        if(slot>=texts_.size())return;
        if(!window_&&text.empty())return;
        if(!window_){
            INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES};
            if(!InitCommonControlsEx(&controls))return;
            window_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE,TOOLTIPS_CLASSW,nullptr,
                WS_POPUP|TTS_NOPREFIX|TTS_ALWAYSTIP,0,0,0,0,owner,nullptr,GetModuleHandleW(nullptr),nullptr);
            if(!window_)return;
            owner_=owner;
            window_layer::Register(window_,window_layer::Kind::Popup,owner);
            direct_write_tooltip::Attach(window_);
            SendMessageW(window_,TTM_SETDELAYTIME,TTDT_INITIAL,600);
            SendMessageW(window_,TTM_SETMAXTIPWIDTH,0,MulDiv(420,static_cast<int>(dpi),96));
            for(std::size_t i=0;i<texts_.size();++i){
                TTTOOLINFOW tool{};tool.cbSize=TTTOOLINFOW_V2_SIZE;tool.hwnd=owner_;tool.uId=i+1;
                tool.uFlags=TTF_SUBCLASS|TTF_TRANSPARENT;tool.lpszText=texts_[i].data();
                SendMessageW(window_,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tool));
            }
        }
        const auto px=[dpi](float value){return static_cast<LONG>(std::lround(value*dpi/96.f));};
        const RECT rect=text.empty()?RECT{}:RECT{px(bounds.x),px(bounds.y),px(bounds.x+bounds.width),px(bounds.y+bounds.height)};
        TTTOOLINFOW tool{};tool.cbSize=TTTOOLINFOW_V2_SIZE;tool.hwnd=owner_;tool.uId=slot+1;
        if(texts_[slot]!=text){
            texts_[slot]=text;tool.lpszText=texts_[slot].data();
            SendMessageW(window_,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&tool));
        }
        if(!EqualRect(&rect, &rects_[slot])){
            rects_[slot]=rect;tool.rect=rect;
            SendMessageW(window_,TTM_NEWTOOLRECTW,0,reinterpret_cast<LPARAM>(&tool));
        }
    }
    void Hide(){if(window_)SendMessageW(window_,TTM_POP,0,0);}
    void Stop(){if(window_&&IsWindow(window_))DestroyWindow(window_);window_=owner_=nullptr;texts_={};rects_={};}
private:
    HWND window_=nullptr,owner_=nullptr;
    std::array<std::wstring,7> texts_{};
    std::array<RECT,7> rects_{};
};
}
