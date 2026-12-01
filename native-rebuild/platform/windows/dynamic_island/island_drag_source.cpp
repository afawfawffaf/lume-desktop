#include "platform/windows/dynamic_island/island_drag_source.h"

// DROPFILES 的结构体定义在 shlobj.h；shellapi.h 只给 DragQueryFileW 这类函数。
// WIN32_LEAN_AND_MEAN 下这两个都不会被 windows.h 带进来，必须显式要。
#include <shlobj.h>
#include <shellapi.h>
#include <objidl.h>
#include <oleidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <new>

namespace lume::platform::windows {
namespace {

// 打包成 CF_HDROP 需要的全局内存：DROPFILES 头 + 一串以 NUL 结尾的宽字符路径
// + 整个列表结束的额外 NUL。这些路径是宽字符，所以 fWide 必须为真。
HGLOBAL PackDropFiles(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return nullptr;
    std::size_t chars = 1;  // 列表结尾那个 NUL
    for (const auto& path : paths) chars += path.size() + 1;
    const std::size_t bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (!memory) return nullptr;
    auto* data = static_cast<DROPFILES*>(GlobalLock(memory));
    if (!data) {
        GlobalFree(memory);
        return nullptr;
    }
    data->pFiles = sizeof(DROPFILES);
    data->fWide = TRUE;
    auto* dest = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(data) + sizeof(DROPFILES));
    for (const auto& path : paths) {
        std::copy(path.begin(), path.end(), dest);
        dest += path.size() + 1;  // GMEM_ZEROINIT 已经写好了这一格 NUL
    }
    GlobalUnlock(memory);
    return memory;
}

// 只有一个 CF_HDROP 的枚举器。自己写二十行，比依赖 shell 的内部头文件省事：
// SHCreateStdEnumFMTETC 声明在 shlobj_core.h，而 WIN32_LEAN_AND_MEAN 下拿不到。
class SingleFormatEnum final : public IEnumFORMATETC {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IEnumFORMATETC) {
            *out = static_cast<IEnumFORMATETC*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto left = --refs_;
        if (!left) delete this;
        return static_cast<ULONG>(left);
    }
    HRESULT STDMETHODCALLTYPE Next(ULONG count, FORMATETC* out, ULONG* fetched) override {
        if (!out || (count > 1 && !fetched)) return E_POINTER;
        if (fetched) *fetched = 0;
        if (count == 0) return S_OK;
        if (index_ >= 1) return S_FALSE;   // 已经取完
        out[0] = Format();
        ++index_;
        if (fetched) *fetched = 1;
        return count == 1 ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG count) override {
        const auto remaining = 1 - index_;
        index_ += std::min<std::size_t>(remaining, count);
        return count <= remaining ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Reset() override {
        index_ = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** out) override {
        if (!out) return E_POINTER;
        auto* copy = new (std::nothrow) SingleFormatEnum();
        if (!copy) return E_OUTOFMEMORY;
        copy->index_ = index_;
        *out = copy;
        return S_OK;
    }

private:
    static FORMATETC Format() {
        FORMATETC format{};
        format.cfFormat = CF_HDROP;
        format.dwAspect = DVASPECT_CONTENT;
        format.lindex = -1;
        format.tymed = TYMED_HGLOBAL;
        return format;
    }
    std::atomic<long> refs_{1};
    std::size_t index_ = 0;
};

}  // namespace

// 一个只提供 CF_HDROP 的 IDataObject。
//
// 刻意做得很窄：不响应 SetData、不枚举其它格式、不做延迟渲染。
// 拖出去的内容就是「这些文件的引用」，多支持一种格式只会让接收方
// 有机会挑到我们没准备好的那一种。
class FileDataObject final : public IDataObject {
public:
    explicit FileDataObject(std::vector<std::wstring> paths) : paths_(std::move(paths)) {}

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IDataObject) {
            *out = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto left = --refs_;
        if (!left) delete this;
        return static_cast<ULONG>(left);
    }

    // IDataObject
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override {
        if (!format || !medium) return E_POINTER;
        if (!Matches(format)) return DV_E_FORMATETC;
        const HGLOBAL memory = PackDropFiles(paths_);
        if (!memory) return E_OUTOFMEMORY;
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        medium->pUnkForRelease = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override {
        // 我们没有「写进调用方给的块」的需求，OLE 也允许不实现。
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
        if (!format) return E_POINTER;
        return Matches(format) ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        // 没有等价格式：返回 DATA_S_SAMEFORMATETC 之外的常规「不一样」。
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override {
        // 拖出去是只读的：接收方不能反过来改我们的内容。
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        // 只有「取数据」方向有意义：我们只提供内容，不接受写入。
        if (direction != DATADIR_GET) return E_NOTIMPL;
        auto* cursor = new (std::nothrow) SingleFormatEnum();
        if (!cursor) return E_OUTOFMEMORY;
        *out = cursor;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

private:
    bool Matches(const FORMATETC* format) const {
        return format->cfFormat == CF_HDROP &&
               format->dwAspect == DVASPECT_CONTENT &&
               format->lindex == -1 &&
               (format->tymed & TYMED_HGLOBAL) != 0;
    }
    std::atomic<long> refs_{1};
    std::vector<std::wstring> paths_;
};

namespace {

// 拖源：告诉 OLE 哪些效果允许、什么时候结束。
// 用默认的拖拽光标，不自绘——用户在别的程序上看到的是系统熟悉的样子。
class FileDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IDropSource) {
            *out = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto left = --refs_;
        if (!left) delete this;
        return static_cast<ULONG>(left);
    }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape) return DRAGDROP_S_CANCEL;
        if ((keys & MK_LBUTTON) == 0) return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        // 让 OLE 用系统光标（复制/禁止/链接）。
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }

private:
    std::atomic<long> refs_{1};
};

}  // namespace

bool DragThresholdExceeded(POINT from, POINT to) {
    // 用系统自己的拖拽阈值，和资源管理器保持一致：单点不会误触，
    // 手抖几像素也不会被当成拖动。
    const int limitX = std::max(1, GetSystemMetrics(SM_CXDRAG));
    const int limitY = std::max(1, GetSystemMetrics(SM_CYDRAG));
    return std::abs(to.x - from.x) > limitX || std::abs(to.y - from.y) > limitY;
}

HRESULT CreateFileDataObject(const std::vector<std::wstring>& paths, IDataObject** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (paths.empty() || std::any_of(paths.begin(), paths.end(), [](const auto& path) {
        return path.empty() || path.find(L'\0') != std::wstring::npos;
    })) return E_INVALIDARG;
    *out = new (std::nothrow) FileDataObject(paths);
    return *out ? S_OK : E_OUTOFMEMORY;
}

bool BeginFileDrag(HWND owner, const std::vector<std::wstring>& paths) {
    if (!owner || paths.empty()) return false;
    // 也允许没有接收目标的调用方发起拖动，租约只覆盖这一次 OLE 会话。
    const HRESULT initialized = OleInitialize(nullptr);
    if (FAILED(initialized)) return false;
    struct OleLease { ~OleLease() { OleUninitialize(); } } oleLease;
    // 拖之前先把捕获放掉：DoDragDrop 期间由 OLE 接管鼠标。
    if (GetCapture() == owner) ReleaseCapture();

    IDataObject* data = nullptr;
    if (FAILED(CreateFileDataObject(paths, &data))) return false;
    auto* source = new (std::nothrow) FileDropSource();
    if (!source) {
        data->Release();
        return false;
    }

    DWORD effect = DROPEFFECT_NONE;
    const HRESULT result = DoDragDrop(data, source, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
    source->Release();
    data->Release();
    // DRAGDROP_S_DROP 表示用户在某个目标上松了手；DRAGDROP_S_CANCEL 表示取消。
    // 两者都说明「拖动发生过」，调用方都不该再把它当成单击。
    return result == DRAGDROP_S_DROP || result == DRAGDROP_S_CANCEL || SUCCEEDED(result);
}

}  // namespace lume::platform::windows
