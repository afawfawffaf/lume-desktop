#include "platform/windows/dynamic_island/island_drop_target.h"
#include "platform/windows/dynamic_island/island_drag_source.h"
#include <cstdio>
#include <string>
#include <vector>

namespace {
IDropTarget* registeredTarget = nullptr;
int oleLeases = 0;
int failures = 0;
void Check(bool ok, const char* reason) {
  if (!ok) { std::fprintf(stderr, "FAIL: %s\n", reason); ++failures; }
}
HRESULT WINAPI CaptureRegistration(HWND hwnd, IDropTarget* target) {
  const auto result = ::RegisterDragDrop(hwnd, target);
  if (SUCCEEDED(result)) registeredTarget = target;
  return result;
}
HRESULT WINAPI AcquireOle(void* reserved) {
  const auto result = ::OleInitialize(reserved);
  if (SUCCEEDED(result)) ++oleLeases;
  return result;
}
void WINAPI ReleaseOle() { --oleLeases; ::OleUninitialize(); }
}

// 捕获传给真正 OLE 注册函数的接口，直接检验生产 DragEnter/Drop 协议。
#define RegisterDragDrop CaptureRegistration
#define OleInitialize AcquireOle
#define OleUninitialize ReleaseOle
#include "platform/windows/dynamic_island/island_drop_target.cpp"
#undef OleUninitialize
#undef OleInitialize
#undef RegisterDragDrop

int main() {
  using namespace lume::platform::windows;
  const auto hwnd = CreateWindowExW(0, L"STATIC", L"Lume OLE regression", WS_POPUP,
                                    0, 0, 32, 32, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  Check(hwnd != nullptr, "create hidden test window");
  if (!hwnd) return 1;
  IDataObject* data = nullptr;
  Check(SUCCEEDED(CreateFileDataObject({L"D:\\文件夹\\文档.txt", L"C:\\two.png"}, &data)), "production file object");
  if (!data) { DestroyWindow(hwnd); return 1; }
  IDropTarget* retained = nullptr;
  {
    IslandDropTarget target;
    std::vector<IslandDropHover> hovers;
    std::vector<std::string> received;
    Check(target.Attach(hwnd, [&](const auto& state) { hovers.push_back(state); },
                        [&](auto paths, POINT) { received = std::move(paths); }), "register without caller OLE setup");
    Check(oleLeases == 1 && registeredTarget, "registration owns one OLE lease");
    if (registeredTarget) {
      retained = registeredTarget;
      retained->AddRef();
      DWORD effect = DROPEFFECT_COPY | DROPEFFECT_LINK;
      Check(retained->DragEnter(data, MK_LBUTTON, {10, 20}, &effect) == S_OK && effect == DROPEFFECT_COPY,
            "enter accepts copyable files");
      Check(!hovers.empty() && hovers.back().over && hovers.back().count == 2, "enter reports actual file count");
      effect = DROPEFFECT_COPY | DROPEFFECT_LINK;
      retained->DragOver(MK_LBUTTON, {12, 22}, &effect);
      Check(effect == DROPEFFECT_COPY && hovers.back().over, "over retains allowed copy effect");
      retained->Drop(data, 0, {12, 22}, &effect);
      Check(received == std::vector<std::string>{"D:\\文件夹\\文档.txt", "C:\\two.png"}, "drop preserves Unicode paths");
      Check(!hovers.back().over, "drop clears hover");
      const auto callbacks = hovers.size();
      effect = DROPEFFECT_LINK;
      retained->DragEnter(data, MK_LBUTTON, {10, 20}, &effect);
      Check(effect == DROPEFFECT_NONE && hovers.size() == callbacks, "link-only source never becomes a copy");
      effect = DROPEFFECT_COPY;
      retained->DragEnter(nullptr, MK_LBUTTON, {10, 20}, &effect);
      Check(effect == DROPEFFECT_NONE, "non-file input never triggers expansion");
    }
    target.Detach();
    Check(oleLeases == 0, "detach releases OLE lease");
    target.Detach();
    Check(oleLeases == 0, "repeated detach is harmless");
  }
  // 外部尚持有 COM 引用时，包装器销毁不能直接删除对象。
  if (retained) {
    void* unknown = nullptr;
    Check(retained->QueryInterface(IID_IUnknown, &unknown) == S_OK && unknown, "retained COM reference survives owner");
    if (unknown) static_cast<IUnknown*>(unknown)->Release();
    retained->Release();
  }
  data->Release();
  DestroyWindow(hwnd);
  if (!failures) std::puts("PASS real OLE registration, file protocol, Unicode and lifetime");
  return failures ? 1 : 0;
}
