#pragma once

#include <windows.h>
#include <objidl.h>

#include <string>
#include <vector>

namespace lume::platform::windows {

// 把一组文件路径拖到别的程序去。
//
// 只做「引用」：拖出去的是 CF_HDROP，接收方按自己的规则处理（资源管理器
// 会复制，聊天软件会当附件）。这里既不移动也不删除原文件。
//
// 必须满足的前置条件（否则 DoDragDrop 会直接失败）：
//  - 调用线程使用 STA 公寓（函数内部取得并释放 OLE 租约）
//  - 在 UI 线程上调用，并且是在一次真实的鼠标按下之后
//
// 返回 true 表示「这次拖动确实发生了」——不管接收方最终有没有接受。
// 调用方据此区分「拖出去」和「只是点了一下」。
bool BeginFileDrag(HWND owner, const std::vector<std::wstring>& paths);

// 调用方持有返回对象的一次引用；生产拖放与测试共用同一套数据协议。
HRESULT CreateFileDataObject(const std::vector<std::wstring>& paths, IDataObject** out);

// 是否够格开始一次拖动：按下的点移动超过系统拖拽阈值。
// 单独抽出来，是因为窗口需要先攒位移、到阈值才调 BeginFileDrag，
// 否则每一次单击都会闪一下拖拽光标。
bool DragThresholdExceeded(POINT from, POINT to);

}  // namespace lume::platform::windows
