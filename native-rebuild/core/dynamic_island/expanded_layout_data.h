#pragma once
#include <cstddef>

namespace lume::dynamic_island {
// Table sizes and read-only declarations. The table bodies live in
// expanded_layout_data.cpp; expanded_widgets.h includes this header for the
// codec functions. Row order must stay identical to the matching tables in
// ui/expanded-widgets.js (both ends number layouts by table row).
//
// 新增一张表时四处必须同步改，否则两端布局编号会岔开：
//   1. expanded_layout_data.cpp 里的数据本体
//   2. 本头的 Count 常量 + extern 声明
//   3. expanded_widgets.h 的 Offset/Maximum 区间常量
//   4. ui/expanded-widgets.js 的表 + offset 常量

// 尺寸常量用 std::size_t：与数组下标的无符号结果类型一致，
// Decode/Encode 里 index>=Count 的比较不会触发符号转换警告。
inline constexpr std::size_t ExpandedShelfSmallCount = 583;
inline constexpr std::size_t ExpandedShelfFiveCount = 1800;
inline constexpr std::size_t ExpandedSixCount = 5040;

extern const unsigned char ExpandedShelfSmallPerms[ExpandedShelfSmallCount][4];
extern const unsigned char ExpandedShelfFivePerms[ExpandedShelfFiveCount][5];
extern const unsigned char ExpandedSixPerms[ExpandedSixCount][6];
}
