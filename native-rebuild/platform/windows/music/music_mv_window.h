#pragma once
#include "core/settings/file_store.h"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace lume::platform::windows {
// A frameless always-on-top surface showing the MV outside the Lume window, so
// the video stays visible over any other application.
//
// It is deliberately not the music card: the card is a desktop widget with snap,
// rounded corners and glass, while this is a plain floating rectangle whose only
// job is to keep playing. It owns no MV state; the shell pushes the same state
// frame the card gets.
class MusicMvWindow final {
public:
    using MessageHandler = std::function<void(const std::wstring &)>;
    struct Options {
        // Where the size and position are remembered; empty disables saving.
        std::string path;
        settings::IFileStore *files = nullptr;
    };
    MusicMvWindow();
    ~MusicMvWindow();
    MusicMvWindow(const MusicMvWindow &) = delete;
    MusicMvWindow &operator=(const MusicMvWindow &) = delete;

    bool Open(HINSTANCE instance, MessageHandler onMessage, std::function<void()> ready = {},
              std::function<void()> closed = {}, Options options = {});
    void Close();
    void RequestClose();
    bool IsOpen() const;
    // True once the document loaded and a post was accepted. A dropped post must
    // never be treated as delivered.
    bool Ready() const;
    void Post(const std::wstring &json);
    HWND Handle() const;

    // Always-on-top toggle. The floating window starts pinned so the MV is not
    // buried by the next window the user clicks.
    void SetPinned(bool pinned);
    bool Pinned() const;
    // Cycles through the preset sizes. Returns the new client size in pixels.
    SIZE CycleSize();
    // Starts a native window move. The page calls this when the video is pressed;
    // Windows then owns the drag, so it stays correct across monitors and DPI.
    void BeginMove();

private:
    struct State;
    std::shared_ptr<State> state_;
};
}  // namespace lume::platform::windows
