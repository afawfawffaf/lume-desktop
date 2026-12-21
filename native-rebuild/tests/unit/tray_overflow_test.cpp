#include "platform/windows/control_center/system_controls.h"
#include <atomic>
#include <cstdio>
#include <thread>

namespace {
template<class F> bool Until(F ready, DWORD timeout = 1200) {
    const auto deadline = GetTickCount64() + timeout;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (ready()) return true;
        Sleep(2);
    } while (GetTickCount64() < deadline);
    return false;
}
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Exercise cross-thread WinEvents without touching Explorer or taking focus.
    const auto popup = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED,
        L"STATIC", L"", WS_POPUP, 0, 0, 120, 60, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!popup || !SetLayeredWindowAttributes(popup, 0, 1, LWA_ALPHA)) return 1;
    ShowWindow(popup, SW_SHOWNOACTIVATE);
    const LONG right = GetSystemMetrics(SM_CXSCREEN), bottom = GetSystemMetrics(SM_CYSCREEN);
    const POINT anchor{right / 2, bottom - 110};
    std::atomic<bool> stopped{false};
    std::thread worker([&] {
        lume::platform::windows::control_center::TrackTrayOverflow(popup, anchor);
        stopped = true;
    });
    const auto aligned = [&] {
        RECT r{};
        return GetWindowRect(popup, &r) && r.left + (r.right - r.left) / 2 == anchor.x && r.bottom == anchor.y;
    };
    int failures = 0;
    const auto check = [&](bool ok, const char* what) {
        if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    };
    check(Until(aligned), "initial placement");
    for (const int height : {60, 119, 60}) {
        SetWindowPos(popup, nullptr, right - 201, bottom - height, 201, height, SWP_NOACTIVATE | SWP_NOZORDER);
        check(Until(aligned), "late bottom-right layout and changing row count");
    }
    ShowWindow(popup, SW_HIDE);
    check(Until([&] { return stopped.load(); }), "release on dismissal");
    worker.join();
    SetWindowPos(popup, nullptr, 0, 0, 120, 60, SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    check(!Until(aligned, 300), "reused window is no longer pinned");
    DestroyWindow(popup);
    return failures ? 1 : 0;
}
