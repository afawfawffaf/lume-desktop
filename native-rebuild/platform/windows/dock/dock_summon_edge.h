#pragma once
#include "core/dock/dock_model.h"
#include <windows.h>
#include <cstddef>
#include <optional>
#include <vector>

namespace lume::platform::windows {
// 本 fork 的 Dock 只停靠底边：把上游四边通用的召唤边判定收窄为屏幕底边。
// `bounds` 是各显示器的完整矩形；光标落在某屏最后一行像素上即返回该屏下标。
class DockSummonEdge {
public:
    void Reset(std::optional<POINT> point, const std::vector<RECT>& screens) {
        touching_ = !point || Target(*point, screens).has_value();
    }

    std::optional<std::size_t> Move(POINT point, const std::vector<RECT>& screens) {
        const auto target = Target(point, screens);
        const bool entered = target.has_value() && !touching_;
        touching_ = target.has_value();
        return entered ? target : std::nullopt;
    }

private:
    static std::optional<std::size_t> Target(POINT point, const std::vector<RECT>& screens) {
        for (std::size_t slot = 0; slot < screens.size(); ++slot) {
            const auto& bounds = screens[slot];
            if (!PtInRect(&bounds, point)) continue;
            if (point.y == bounds.bottom - 1) return slot;
            return std::nullopt;
        }
        return std::nullopt;
    }

    bool touching_ = true;
};
}  // namespace lume::platform::windows
