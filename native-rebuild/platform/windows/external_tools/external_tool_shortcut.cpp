#include "platform/windows/external_tools/external_tool_shortcut.h"
#include "platform/windows/diagnostics/runtime_log.h"

namespace lume::platform::windows {
namespace {
// Hotkey ids are per-window, so one id per slot is enough and keeps WM_HOTKEY's
// wParam directly indexable.
constexpr int HotkeyIdBase = 0x7e1;

UINT ToHotkeyModifiers(unsigned modifiers) {
    UINT value = 0;
    if (modifiers & 1) value |= MOD_ALT;
    if (modifiers & 2) value |= MOD_CONTROL;
    if (modifiers & 4) value |= MOD_SHIFT;
    if (modifiers & 8) value |= MOD_WIN;
    // Without this the shortcut also fires while the modifier is being held for
    // another combination, which makes it feel random.
    if (value) value |= MOD_NOREPEAT;
    return value;
}

// Slot order matches the page: it is also the order the user reads them in.
constexpr external_tools::Mode SlotModes[] = {
    external_tools::Mode::Capture, external_tools::Mode::Long, external_tools::Mode::Video,
    external_tools::Mode::Ocr, external_tools::Mode::Qr, external_tools::Mode::Pin,
    external_tools::Mode::Demo, external_tools::Mode::Edit,
};
}  // namespace

bool DecodeShortcut(unsigned shortcut, UINT& modifiers, UINT& virtualKey) {
    modifiers = 0;
    virtualKey = 0;
    if (!shortcut) return false;
    const unsigned key = shortcut % 256;
    const unsigned flags = shortcut / 256;
    // A bare key with no modifier would swallow that key system-wide, so it is
    // refused: the page never offers one, and a hand-edited value must not
    // either.
    if (!key || !flags) return false;
    modifiers = ToHotkeyModifiers(flags);
    virtualKey = key;
    return modifiers != 0;
}

std::size_t ExternalToolShortcut::ModeSlot(external_tools::Mode mode) noexcept {
    for (std::size_t i = 0; i < SlotCount; ++i)
        if (SlotModes[i] == mode) return i;
    return SlotCount;
}

external_tools::Mode ExternalToolShortcut::SlotMode(std::size_t slot) noexcept {
    return slot < SlotCount ? SlotModes[slot] : external_tools::Mode::None;
}

struct ExternalToolShortcut::Impl {
    HWND owner = nullptr;
    std::array<unsigned, SlotCount> codes{};
    std::array<bool, SlotCount> registered{};

    bool Register(std::size_t slot, unsigned value) {
        UINT modifiers = 0, key = 0;
        if (!owner || slot >= SlotCount || !DecodeShortcut(value, modifiers, key)) return false;
        if (registered[slot]) {
            UnregisterHotKey(owner, HotkeyIdBase + static_cast<int>(slot));
            registered[slot] = false;
        }
        if (!RegisterHotKey(owner, HotkeyIdBase + static_cast<int>(slot), modifiers, key)) {
            // Another program owns it. Report rather than silently restoring a
            // combination the user did not ask for.
            diag::Log("external-tool", "shortcut slot " + std::to_string(slot) + " unavailable, error " +
                std::to_string(GetLastError()));
            codes[slot] = 0;
            return false;
        }
        registered[slot] = true;
        codes[slot] = value;
        return true;
    }

    void Release() {
        if (owner) {
            for (std::size_t i = 0; i < SlotCount; ++i)
                if (registered[i]) UnregisterHotKey(owner, HotkeyIdBase + static_cast<int>(i));
        }
        registered.fill(false);
        codes.fill(0);
    }
};

ExternalToolShortcut::ExternalToolShortcut() : impl_(std::make_unique<Impl>()) {}
ExternalToolShortcut::~ExternalToolShortcut() { impl_->Release(); }

void ExternalToolShortcut::Start(HWND owner, const std::array<unsigned, SlotCount>& saved) {
    impl_->Release();
    impl_->owner = owner;
    if (!owner) return;
    for (std::size_t i = 0; i < SlotCount; ++i)
        if (saved[i]) impl_->Register(i, saved[i]);
}

bool ExternalToolShortcut::Configure(std::size_t slot, unsigned shortcut) {
    if (slot >= SlotCount) return false;
    if (!shortcut) {
        if (impl_->registered[slot]) {
            UnregisterHotKey(impl_->owner, HotkeyIdBase + static_cast<int>(slot));
            impl_->registered[slot] = false;
        }
        impl_->codes[slot] = 0;
        return true;
    }
    return impl_->Register(slot, shortcut);
}

unsigned ExternalToolShortcut::Shortcut(std::size_t slot) const {
    return slot < SlotCount ? impl_->codes[slot] : 0;
}

void ExternalToolShortcut::Stop() { impl_->Release(); }

}  // namespace lume::platform::windows
