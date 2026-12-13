#pragma once
#include "core/external_tools/external_tool.h"
#include <windows.h>
#include <array>
#include <functional>
#include <memory>

namespace lume::platform::windows {

// Per-mode global shortcuts that launch the external tool without the user
// opening Lume first. Lume owns the registrations, so the tool never has to
// stay resident and its own hotkeys stay untouched: the two cannot fight over
// a key because only Lume registers these.
//
// One shortcut per mode, because each capability is a separate thing to reach
// for: long screenshots and recording have nothing to do with each other.
class ExternalToolShortcut final {
public:
    // Number of slots: one per launchable mode (see ModeSlot).
    static constexpr std::size_t SlotCount = 8;
    // Sent to the owner window when a shortcut fires; wParam carries the slot.
    static constexpr UINT InvokeMessage = WM_APP + 0x6e1;

    ExternalToolShortcut();
    ~ExternalToolShortcut();
    ExternalToolShortcut(const ExternalToolShortcut&) = delete;
    ExternalToolShortcut& operator=(const ExternalToolShortcut&) = delete;

    // Maps a mode to its slot. Modes that cannot run from a single key (the
    // editor and the demo canvas need content first) return SlotCount.
    static std::size_t ModeSlot(external_tools::Mode) noexcept;
    static external_tools::Mode SlotMode(std::size_t slot) noexcept;

    // Binds `owner` and registers every stored combination. Called once at
    // startup with the saved table.
    void Start(HWND owner, const std::array<unsigned, SlotCount>& saved);
    // Registers one slot. Returns false when another program already owns the
    // combination; the previous binding for that slot is kept in that case.
    bool Configure(std::size_t slot, unsigned shortcut);
    // The combination registered for a slot, or 0 when none is.
    unsigned Shortcut(std::size_t slot) const;
    void Stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Converts Lume's key+256*modifiers encoding to RegisterHotKey's arguments.
// Exposed so the encoding is verified in one place instead of being re-derived
// at each call site.
bool DecodeShortcut(unsigned shortcut, UINT& modifiers, UINT& virtualKey);

}  // namespace lume::platform::windows
