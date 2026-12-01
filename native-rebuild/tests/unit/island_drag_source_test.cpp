// 拖出：阈值判定与 CF_HDROP 打包。
//
// 拖动门槛和剪贴板里那份 CF_HDROP 是同一套数据，所以这两件事最值得测：
//  - 阈值太小会让每次单击都闪一下拖拽光标
//  - 打包错一位，接收方就只能拿到半个路径
#include "platform/windows/dynamic_island/island_drag_source.h"
#include "platform/windows/dynamic_island/island_drop_target.h"

#include <windows.h>
// DROPFILES 的结构体定义在 shlobj.h（shellapi.h 只给函数声明），
// DragQueryFileW 反而在 shellapi.h 里，两个都要。
#include <shlobj.h>
#include <shellapi.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

using lume::platform::windows::DragThresholdExceeded;

int failures = 0;

void Check(bool ok, const std::string& what) {
    if (ok) return;
    std::printf("FAIL %s\n", what.c_str());
    ++failures;
}

// 直接调用正式 IDataObject，避免测试里的第二套打包逻辑掩盖生产问题。
HGLOBAL PackForTest(const std::vector<std::wstring>& paths) {
    IDataObject* object = nullptr;
    if (FAILED(lume::platform::windows::CreateFileDataObject(paths, &object))) return nullptr;
    FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium{};
    const HRESULT result = object->GetData(&format, &medium);
    object->Release();
    return SUCCEEDED(result) ? medium.hGlobal : nullptr;
}

void ThresholdRejectsSmallJitter() {
    POINT from{100, 100};
    // 完全不动：一定不算拖。
    Check(!DragThresholdExceeded(from, POINT{100, 100}), "原地不动不算拖动");
    // 一两个像素：手抖，也不算。
    Check(!DragThresholdExceeded(from, POINT{101, 101}), "1px 抖动不算拖动");
    Check(!DragThresholdExceeded(from, POINT{102, 102}), "2px 抖动不算拖动");
}

void ThresholdAcceptsRealDrag() {
    POINT from{100, 100};
    // 拖出很远：一定算。
    Check(DragThresholdExceeded(from, POINT{400, 400}), "长距离拖动成立");
    Check(DragThresholdExceeded(from, POINT{0, 100}), "向左拖动成立");
    Check(DragThresholdExceeded(from, POINT{100, 0}), "向上拖动成立");
}

void ThresholdUsesSystemMetric() {
    // 阈值来自系统设置，改写后我们的判定要跟着变。
    const int originalX = GetSystemMetrics(SM_CXDRAG);
    Check(originalX > 0, "系统拖拽阈值是正数");
    // 至少要在阈值边界外一格才算拖。
    POINT from{0, 0};
    POINT beyond{originalX + 1, 0};
    Check(DragThresholdExceeded(from, beyond), "超过系统阈值算拖动");
    POINT within{originalX - 1 > 0 ? originalX - 1 : 0, 0};
    if (originalX > 1) Check(!DragThresholdExceeded(from, within), "阈值以内不算拖动");
}

void PackRoundTripsPaths() {
    const std::vector<std::wstring> paths{
        L"D:\\some\\file.txt",
        L"D:\\路径 带中文\\文档.docx",
        L"C:\\a.png",
    };
    HGLOBAL memory = PackForTest(paths);
    Check(memory != nullptr, "打包成功");
    if (!memory) return;

    const auto drop = static_cast<HDROP>(memory);
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    Check(count == paths.size(), "路径数量对得上");

    for (UINT i = 0; i < count && i < paths.size(); ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        Check(length == paths[i].size(), "第 " + std::to_string(i) + " 条长度对");
        std::wstring read(length + 1, L'\0');
        DragQueryFileW(drop, i, read.data(), length + 1);
        read.resize(length);
        Check(read == paths[i], "第 " + std::to_string(i) + " 条内容对（含中文路径）");
    }

    // 头部的两个字段接收方会读，必须是宽字符模式。
    const auto* header = static_cast<const DROPFILES*>(GlobalLock(memory));
    Check(header && header->fWide && header->pFiles == sizeof(DROPFILES), "头部使用宽字符和正确偏移");
    if (header) GlobalUnlock(memory);

    GlobalFree(memory);
}

void PackEmptyYieldsNothing() {
    Check(PackForTest({}) == nullptr, "空列表不产生句柄");
}

void DataObjectProtocol() {
    IDataObject* object = nullptr;
    Check(SUCCEEDED(lume::platform::windows::CreateFileDataObject({L"D:\\example.txt"}, &object)), "正式数据对象可创建");
    if (!object) return;
    FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    Check(object->QueryGetData(&format) == S_OK, "支持文件格式");
    format.tymed = TYMED_ISTREAM;
    Check(FAILED(object->QueryGetData(&format)), "拒绝不支持的存储介质");
    IEnumFORMATETC* cursor = nullptr;
    Check(object->EnumFormatEtc(DATADIR_GET, &cursor) == S_OK, "可枚举正式对象的格式");
    if (cursor) {
        Check(cursor->Skip(1) == S_OK, "精确跳过剩余一项成功");
        Check(cursor->Next(1, &format, nullptr) == S_FALSE, "跳过后枚举结束");
        cursor->Reset();
        IEnumFORMATETC* clone = nullptr;
        Check(cursor->Clone(&clone) == S_OK && clone, "克隆枚举器");
        ULONG fetched = 0;
        Check(cursor->Next(1, &format, &fetched) == S_OK && fetched == 1 &&
              format.cfFormat == CF_HDROP && format.tymed == TYMED_HGLOBAL, "枚举正式文件格式");
        if (clone) {
            Check(clone->Next(1, &format, nullptr) == S_OK, "克隆保有独立游标");
            clone->Release();
        }
        cursor->Release();
    }
    object->Release();
}

void TargetOwnsOleRegistration() {
    // 不预先初始化 OLE：目标必须自己取得租约，并能安全重复绑定同一窗口。
    const auto window = CreateWindowExW(0, L"STATIC", L"Lume drop registration test", WS_POPUP,
                                        0, 0, 32, 32, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(window != nullptr, "创建隐藏接收窗口");
    if (!window) return;
    lume::platform::windows::IslandDropTarget first, second;
    Check(first.Attach(window, {}, {}), "目标自行初始化 OLE 并注册");
    Check(!second.Attach(window, {}, {}), "重复注册失败不影响原目标");
    first.Detach();
    Check(second.Attach(window, {}, {}), "注销后同一窗口可重新绑定");
    second.Detach();
    second.Detach();
    DestroyWindow(window);
}

}  // namespace

int main() {
    ThresholdRejectsSmallJitter();
    ThresholdAcceptsRealDrag();
    ThresholdUsesSystemMetric();
    PackRoundTripsPaths();
    PackEmptyYieldsNothing();
    DataObjectProtocol();
    TargetOwnsOleRegistration();
    if (failures == 0) std::printf("drag-out: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
