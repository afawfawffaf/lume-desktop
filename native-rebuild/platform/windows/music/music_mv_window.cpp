#include "platform/windows/music/music_mv_window.h"
#include "platform/windows/debug_switches.h"

#include "core/widget/widget_preferences.h"
#include "core/widget/widget_preferences_store.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/webview_com_support.h"
#include "platform/windows/lume_resource.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "vendor/nlohmann/json.hpp"
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <algorithm>
#include <cstring>
#include <deque>
#include <filesystem>
#include <shlobj.h>
#include <string_view>
#include <vector>
#include <windowsx.h>

namespace lume::platform::windows {
using namespace webview_detail;
namespace {
constexpr wchar_t kClass[] = L"LumeMusicMvWindow";
constexpr wchar_t kPageUrl[] = L"https://lume.local/music-mv-window.html";
constexpr UINT kDeliver = WM_APP + 0x6e8;
constexpr wchar_t kWebView3Id[] = L"{A0D6DF20-3B92-416D-AA0C-437A9C727857}";
constexpr wchar_t kController2Id[] = L"{c979903e-d4ca-4228-92eb-47ee3fa96eab}";

// The window is freely resizable; these bounds only keep it usable. The minimum
// is small enough to sit in a corner, the maximum stops a stray drag from
// covering the whole desktop.
constexpr widget::Limits kLimits{480, 270, 200, 112, 1920, 1080, false};
// Width in logical pixels of the border band left to the window procedure for
// resizing. The WebView is inset by this much, so the frame's edges still get
// their own hit tests.
constexpr int kGrip = 6;

std::filesystem::path ExecutableDirectory() {
    std::wstring buffer(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
}

std::filesystem::path ProfileDirectory() {
    PWSTR raw = nullptr;
    std::filesystem::path result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw))) {
        result = std::filesystem::path(raw) / L"Lume" / L"WebView2";
        CoTaskMemFree(raw);
    }
    return result;
}

bool IsPageUrl(const wchar_t *url) {
    if (!url) return false;
    const std::wstring_view value(url);
    const std::wstring_view page(kPageUrl);
    return value == page ||
           (value.size() > page.size() && value.substr(0, page.size()) == page && value[page.size()] == L'#');
}

// The preferences store writes the path it is handed verbatim, so a bare filename
// has to be joined to the user data root here. An absolute path is kept as-is.
std::string ResolvePath(const std::string &path) {
    if (path.empty()) return path;
    const auto as_path = std::filesystem::u8path(path);
    if (as_path.is_absolute()) return path;
    const auto root = platform::windows::GetUserDataRootPath();
    if (root.empty()) return path;
    return (std::filesystem::u8path(root) / as_path).u8string();
}

}  // namespace

struct MusicMvWindow::State : std::enable_shared_from_this<MusicMvWindow::State> {
    HWND hwnd = nullptr;
    HINSTANCE instance = nullptr;
    MessageHandler onMessage;
    std::function<void()> onReady;
    std::function<void()> onClosed;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    HMODULE loader = nullptr;
    std::wstring profile;
    std::deque<std::wstring> inbox;
    bool ready = false;
    bool closing = false;
    bool pinned = true;
    // Set while the native move loop runs, so the loop's own WM_MOVING messages
    // are not mistaken for user resizes.
    bool moving = false;
    Options options;
    // The size the user dragged to, remembered across sessions.
    widget::Preferences bounds = widget::Defaults(kLimits);

    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);

    void Post(const std::wstring &json) {
        if (!view || closing) return;
        view->PostWebMessageAsJson(json.c_str());
    }

    void Fail() {
        if (hwnd && !closing) DestroyWindow(hwnd);
    }

    bool Initialize() {
        const auto directory = ExecutableDirectory();
        std::error_code ec;
        if (!std::filesystem::is_regular_file(directory / L"ui" / L"music-mv-window.html", ec))
            return false;
        loader = LoadLibraryExW((directory / L"WebView2Loader.dll").c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!loader) return false;
        using Create = HRESULT(STDAPICALLTYPE *)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions *,
                                                 ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);
        auto address = GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions");
        Create create = nullptr;
        static_assert(sizeof(create) == sizeof(address));
        std::memcpy(&create, &address, sizeof(create));
        if (profile.empty()) profile = ProfileDirectory();
        if (!create || profile.empty()) return false;
        auto created = Handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT,
                               ICoreWebView2Environment *>(
            L"{7c1a5b3e-2f4d-4a91-9c3b-6d8e0f2a4b57}",
            [self = shared_from_this()](HRESULT result, ICoreWebView2Environment *made) {
                if (self->closing) return S_OK;
                if (FAILED(result) || !made) {
                    self->Fail();
                    return S_OK;
                }
                self->CreateController(made);
                return S_OK;
            });
        if (!created) return false;
        // The floating surface is always on top, so it is created in front of
        // everything the user is doing; the debug switch is honoured the same
        // way the other pages honour it.
        Microsoft::WRL::ComPtr<CoreWebView2EnvironmentOptions> debugOptions;
        ICoreWebView2EnvironmentOptions *environmentOptions = nullptr;
        const auto arguments = debug_switches::AdditionalBrowserArguments();
        if (!arguments.empty()) {
            debugOptions = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
            if (debugOptions && SUCCEEDED(debugOptions->put_AdditionalBrowserArguments(arguments.c_str())))
                environmentOptions = debugOptions.Get();
        }
        const auto result = create(nullptr, profile.c_str(), environmentOptions, created.Get());
        if (FAILED(result)) return false;
        return true;
    }

    void CreateController(ICoreWebView2Environment *environment);
    void Attach(ICoreWebView2Controller *created);
    void Resize();
    void ApplyPin();
    void BeginMove();
    // Records the live rectangle so the next open restores it.
    void SaveBounds();
};

void MusicMvWindow::State::CreateController(ICoreWebView2Environment *environment) {
    auto completed = Handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT,
                             ICoreWebView2Controller *>(
        L"{3d9f8a21-5b6c-4e07-8a12-9f4c7d2e5b83}",
        [self = shared_from_this()](HRESULT result, ICoreWebView2Controller *made) {
            if (self->closing) return S_OK;
            if (FAILED(result) || !made) {
                self->Fail();
                return S_OK;
            }
            self->Attach(made);
            return S_OK;
        });
    if (!completed || FAILED(environment->CreateCoreWebView2Controller(hwnd, completed.Get())))
        Fail();
}

void MusicMvWindow::State::Attach(ICoreWebView2Controller *created) {
    controller.CopyFrom(created);
    if (FAILED(controller->get_CoreWebView2(view.Put())) || !view) {
        Fail();
        return;
    }
    ComPtr<ICoreWebView2_3> mapped;
    if (FAILED(view->QueryInterface(InterfaceId(kWebView3Id), reinterpret_cast<void **>(mapped.Put()))) ||
        FAILED(mapped->SetVirtualHostNameToFolderMapping(L"lume.local", (ExecutableDirectory() / L"ui").c_str(),
                                                         COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS))) {
        Fail();
        return;
    }
    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(view->get_Settings(settings.Put()))) {
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_IsZoomControlEnabled(FALSE);
        // Script dialogs stay disabled: this page never uses window.prompt, and
        // the music surfaces learned that WebView2 suppresses them anyway.
        settings->put_AreDefaultScriptDialogsEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
    }
    // The window is frameless and the page paints its own black background, so
    // the WebView must not add an opaque layer of its own.
    ComPtr<ICoreWebView2Controller2> colored;
    if (SUCCEEDED(controller->QueryInterface(InterfaceId(kController2Id),
                                             reinterpret_cast<void **>(colored.Put())))) {
        colored->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{0, 0, 0, 255});
    }
    Resize();
    auto message = Handler<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2 *,
                           ICoreWebView2WebMessageReceivedEventArgs *>(
        L"{8e2b6c14-7a3f-4d95-b0c8-5e1a9d3f7c62}",
        [weak = weak_from_this()](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) {
            // Weak on purpose: State owns the WebView, and a strong handler
            // capture would keep the controller alive after the window closes.
            const auto self = weak.lock();
            if (!self || self->closing) return S_OK;
            LPWSTR source = nullptr, data = nullptr;
            if (SUCCEEDED(args->get_Source(&source)) && IsPageUrl(source) &&
                SUCCEEDED(args->get_WebMessageAsJson(&data)) && data) {
                self->ready = true;
                const auto length = wcsnlen(data, 8193);
                if (length <= 8192 && self->inbox.size() < 64) {
                    self->inbox.emplace_back(data, length);
                    if (!PostMessageW(self->hwnd, kDeliver, 0, 0)) self->inbox.pop_back();
                }
            }
            if (source) CoTaskMemFree(source);
            if (data) CoTaskMemFree(data);
            return S_OK;
        });
    EventRegistrationToken token{};
    view->add_WebMessageReceived(message.Get(), &token);

    const auto weak = weak_from_this();
    auto loaded = Handler<ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2 *,
                          ICoreWebView2NavigationCompletedEventArgs *>(
        L"{b4c8e291-6f5a-4a37-9d02-3c7e1f8a5b46}",
        [weak](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *) {
            const auto self = weak.lock();
            if (!self || self->closing) return S_OK;
            if (self->onReady) self->onReady();
            return S_OK;
        });
    EventRegistrationToken loadedToken{};
    view->add_NavigationCompleted(loaded.Get(), &loadedToken);
    if (FAILED(view->Navigate(kPageUrl))) Fail();
}

void MusicMvWindow::State::Resize() {
    if (!controller || !hwnd) return;
    RECT client{};
    GetClientRect(hwnd, &client);
    // The WebView is inset by the grip band: the frame's edges must stay exposed
    // to the window procedure, otherwise the WebView child window receives the
    // hit test and the surface can never be resized by dragging its border.
    const int grip = MulDiv(kGrip, static_cast<int>(GetDpiForWindow(hwnd)), 96);
    RECT viewport{client.left + grip, client.top + grip, client.right - grip, client.bottom - grip};
    if (viewport.right <= viewport.left || viewport.bottom <= viewport.top) viewport = client;
    controller->put_Bounds(viewport);
}

void MusicMvWindow::State::ApplyPin() {
    if (!hwnd) return;
    SetWindowPos(hwnd, pinned ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// Hands the move to Windows. Doing it in CSS would leave the window behind the
// cursor on a high-DPI or multi-monitor setup, and would not survive the page
// losing the pointer.
void MusicMvWindow::State::BeginMove() {
    if (!hwnd || moving) return;
    moving = true;
    ReleaseCapture();
    SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    moving = false;
}

void MusicMvWindow::State::SaveBounds() {
    if (!hwnd || options.path.empty()) return;
    RECT client{};
    if (!GetClientRect(hwnd, &client)) return;
    RECT window{};
    if (!GetWindowRect(hwnd, &window)) return;
    const auto dpi = GetDpiForWindow(hwnd);
    const int scale = static_cast<int>(dpi ? dpi : 96);
    widget::Preferences next = bounds;
    next.placed = true;
    // Stored in logical pixels so the saved size survives a DPI change.
    next.width = MulDiv(client.right - client.left, 96, scale);
    next.height = MulDiv(client.bottom - client.top, 96, scale);
    next.x = MulDiv(window.left, 96, scale);
    next.y = MulDiv(window.top, 96, scale);
    next = widget::Clamped(next, kLimits);
    if (!widget::Valid(next, kLimits)) return;
    bounds = next;
    // The store writes the path it is given verbatim, so the file has to be
    // resolved against the user data root here; a bare name would land in the
    // process's working directory instead of beside the other preferences.
    platform::windows::LocalSettingsFileStore local;
    widget::PreferencesStore store(options.files ? *options.files : local, kLimits);
    store.Save(ResolvePath(options.path), next);
}

LRESULT CALLBACK MusicMvWindow::State::Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto *self = reinterpret_cast<State *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
        case WM_NCCREATE: {
            auto *created = reinterpret_cast<CREATESTRUCTW *>(lParam);
            auto *state = static_cast<State *>(created->lpCreateParams);
            state->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            return TRUE;
        }
        case WM_SIZE:
            if (self) self->Resize();
            return 0;
        case WM_EXITSIZEMOVE:
            // The user finished dragging or resizing: remember where it ended up.
            if (self) self->SaveBounds();
            return 0;
        case kDeliver:
            if (self && !self->closing) {
                while (!self->inbox.empty()) {
                    auto json = std::move(self->inbox.front());
                    self->inbox.pop_front();
                    if (self->onMessage) self->onMessage(json);
                }
            }
            return 0;
        case WM_CLOSE:
            if (self && !self->closing) {
                self->closing = true;
                self->SaveBounds();
                if (self->onClosed) self->onClosed();
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (self) {
                self->closing = true;
                self->hwnd = nullptr;
                // Releasing the controller also releases its environment. The
                // message handler is weak, so no handler cycle keeps it alive.
                self->ready = false;
                self->inbox.clear();
                self->view.Reset();
                self->controller.Reset();
            }
            return 0;
        case WM_NCCALCSIZE:
            // WS_THICKFRAME gives the window a resize border, but its default
            // non-client area would also add a visible frame. Returning 0 with
            // wParam set keeps the client area equal to the whole window while
            // Windows still supplies the resize hit tests.
            if (wParam) return 0;
            return DefWindowProcW(hwnd, message, wParam, lParam);
        case WM_NCHITTEST: {
            // The surface is frameless, so the edges must opt into resize
            // themselves: without this the window could only be moved, never
            // resized, and the user asked for an arbitrary size.
            RECT client{};
            GetClientRect(hwnd, &client);
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &point);
            constexpr int kEdge = 8;
            const bool left = point.x < kEdge;
            const bool right = point.x >= client.right - kEdge;
            const bool top = point.y < kEdge;
            const bool bottom = point.y >= client.bottom - kEdge;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            // The body belongs to the page: it owns the drag gesture and the
            // control strip, so returning HTCLIENT keeps its buttons clickable.
            return HTCLIENT;
        }
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

MusicMvWindow::MusicMvWindow() = default;
MusicMvWindow::~MusicMvWindow() = default;

bool MusicMvWindow::Open(HINSTANCE instance, MessageHandler onMessage, std::function<void()> ready,
                         std::function<void()> closed, Options options) {
    if (state_ && state_->hwnd) return true;
    auto state = std::make_shared<State>();
    state->instance = instance;
    state->onMessage = std::move(onMessage);
    state->onReady = std::move(ready);
    state->onClosed = std::move(closed);
    state->options = std::move(options);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = State::Proc;
    wc.lpszClassName = kClass;
    wc.style = CS_DBLCLKS;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_LUME_APP));
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    // Restore the size and position the user left the surface at. The store
    // validates against the same limits the window enforces, so a file from an
    // older build cannot create an unusable window.
    widget::Preferences saved = widget::Defaults(kLimits);
    if (!state->options.path.empty()) {
        platform::windows::LocalSettingsFileStore local;
        widget::PreferencesStore store(state->options.files ? *state->options.files : local, kLimits);
        const auto loaded = store.Load(ResolvePath(state->options.path));
        if (loaded.state != widget::LoadState::Failed) saved = loaded.value;
    }
    if (!widget::Valid(saved, kLimits)) saved = widget::Defaults(kLimits);
    state->bounds = saved;

    // Park it in the bottom-right of the work area on first run: out of the way
    // of whatever the user is doing, and the usual place for a floating video.
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    // The saved rectangle is in logical pixels. This process is per-monitor DPI
    // aware, so CreateWindowExW takes physical pixels: convert up front, or a
    // saved 480 renders as 480 device pixels and looks smaller on a 150% display.
    const UINT createDpi = GetDpiForSystem();
    const int createScale = static_cast<int>(createDpi ? createDpi : 96);
    const int margin = 24;
    const int width = MulDiv(saved.width, createScale, 96);
    const int height = MulDiv(saved.height, createScale, 96);
    const int x = saved.placed
                      ? std::clamp(MulDiv(saved.x, createScale, 96), static_cast<int>(work.left),
                                   std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width))
                      : work.right - width - margin;
    const int y = saved.placed
                      ? std::clamp(MulDiv(saved.y, createScale, 96), static_cast<int>(work.top),
                                   std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height))
                      : work.bottom - height - margin;
    // WS_EX_TOOLWINDOW keeps it out of the taskbar and Alt+Tab: it is an
    // accessory to the player, not a document the user switches to.
    // WS_THICKFRAME is what actually makes the edges draggable; without it the
    // window has no resize border at all and only the in-page button could
    // change its size. The frame is made invisible in WM_NCCALCSIZE.
    const HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClass, L"Lume MV",
                                      WS_POPUP | WS_THICKFRAME, x, y, width, height, nullptr, nullptr,
                                      instance, state.get());
    if (!hwnd) return false;
    state_ = state;
    state->ApplyPin();
    if (!state->Initialize()) {
        DestroyWindow(hwnd);
        state_ = nullptr;
        return false;
    }
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    return true;
}

void MusicMvWindow::Close() {
    if (!state_) return;
    if (state_->hwnd) {
        state_->closing = true;
        DestroyWindow(state_->hwnd);
        state_->hwnd = nullptr;
    }
    state_.reset();
}

void MusicMvWindow::RequestClose() {
    if (state_ && state_->hwnd) PostMessageW(state_->hwnd, WM_CLOSE, 0, 0);
}

bool MusicMvWindow::IsOpen() const { return state_ && state_->hwnd != nullptr && !state_->closing; }

bool MusicMvWindow::Ready() const { return state_ && state_->ready; }

void MusicMvWindow::Post(const std::wstring &json) {
    if (state_) state_->Post(json);
}

HWND MusicMvWindow::Handle() const { return state_ ? state_->hwnd : nullptr; }

void MusicMvWindow::SetPinned(bool pinned) {
    if (!state_) return;
    state_->pinned = pinned;
    state_->ApplyPin();
}

bool MusicMvWindow::Pinned() const { return state_ && state_->pinned; }

SIZE MusicMvWindow::CycleSize() {
    if (!state_ || !state_->hwnd) return SIZE{0, 0};
    // Free resizing is the primary way to size the surface (the frame's edges
    // are resize handles). This button is the way back: it restores the default
    // rectangle, which is what a user reaches for after dragging it too small.
    const auto dpi = GetDpiForWindow(state_->hwnd);
    const int scale = static_cast<int>(dpi ? dpi : 96);
    const auto defaults = widget::Defaults(kLimits);
    const int width = MulDiv(defaults.width, scale, 96);
    const int height = MulDiv(defaults.height, scale, 96);
    SetWindowPos(state_->hwnd, nullptr, 0, 0, width, height,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    state_->SaveBounds();
    RECT client{};
    GetClientRect(state_->hwnd, &client);
    return SIZE{client.right - client.left, client.bottom - client.top};
}

void MusicMvWindow::BeginMove() {
    if (state_) state_->BeginMove();
}

}  // namespace lume::platform::windows
