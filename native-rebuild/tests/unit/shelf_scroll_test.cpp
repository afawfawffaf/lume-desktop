// 剪贴板列表的滚动规则：滚轮与点击滚动条共用同一套边界。
//
// 这两条以前各写各的，而且绘制从来没读过滚动位置，所以滚轮完全没反应、
// 点滚动条也只是在内部改了个没人用的数。这里把规则钉死。
#include "core/dynamic_island/expanded_widgets.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

void Check(bool ok, const std::string& what) {
    if (ok) return;
    std::printf("FAIL %s\n", what.c_str());
    ++failures;
}

void CheckOffset(const lume::dynamic_island::ShelfScroll& scroll, int expected,
                 const std::string& what) {
    if (scroll.offset == expected) return;
    std::printf("FAIL %s: expected %d, got %d\n", what.c_str(), expected, scroll.offset);
    ++failures;
}

// 一屏 3 行是卡片的固定布局。
constexpr int Visible = 3;

void EmptyAndShortListsCannotScroll() {
    lume::dynamic_island::ShelfScroll scroll;
    scroll.Wheel(-120, 0, Visible);
    CheckOffset(scroll, 0, "空列表向下滚仍是 0");
    scroll.Wheel(120, 0, Visible);
    CheckOffset(scroll, 0, "空列表向上滚仍是 0");

    // 记录数正好等于一屏，不该出现滚动位置。
    scroll.Wheel(-120, Visible, Visible);
    CheckOffset(scroll, 0, "刚好一屏时不滚");
    scroll.Cycle(Visible, Visible);
    CheckOffset(scroll, 0, "刚好一屏时点滚动条不动");
}

void WheelMovesOneRowPerNotch() {
    lume::dynamic_island::ShelfScroll scroll;
    scroll.Wheel(-120, 10, Visible);          // 向下 = 更旧
    CheckOffset(scroll, 1, "向下一格走一行");
    scroll.Wheel(-120, 10, Visible);
    CheckOffset(scroll, 2, "再向下一格走两行");
    scroll.Wheel(120, 10, Visible);           // 向上 = 更新
    CheckOffset(scroll, 1, "向上一格回一行");
}

void WheelStopsAtBothEnds() {
    lume::dynamic_island::ShelfScroll scroll;
    // 10 条记录、一屏 3 行 -> 最大偏移 7。
    for (int i = 0; i < 50; ++i) scroll.Wheel(-120, 10, Visible);
    CheckOffset(scroll, 7, "滚到底停在最后");

    for (int i = 0; i < 50; ++i) scroll.Wheel(120, 10, Visible);
    CheckOffset(scroll, 0, "滚回顶停在 0");
}

void CycleWrapsAround() {
    lume::dynamic_island::ShelfScroll scroll;
    scroll.Cycle(10, Visible);
    CheckOffset(scroll, 1, "点一下往后翻");
    for (int i = 0; i < 6; ++i) scroll.Cycle(10, Visible);
    CheckOffset(scroll, 7, "翻到最后一行");
    scroll.Cycle(10, Visible);
    CheckOffset(scroll, 0, "到底再点回到开头");
}

void ClampAfterListShrinks() {
    lume::dynamic_island::ShelfScroll scroll;
    for (int i = 0; i < 7; ++i) scroll.Wheel(-120, 10, Visible);
    CheckOffset(scroll, 7, "先滚到底");

    // 删掉几条之后再画：位置必须收回来，否则会指向不存在的行。
    scroll.Clamp(4, Visible);
    CheckOffset(scroll, 1, "记录变少后位置收回到新的末尾");

    scroll.Clamp(2, Visible);
    CheckOffset(scroll, 0, "记录不足一屏时归零");

    // 负数也收回来（列表清空后仍留着旧值的情形）。
    lume::dynamic_island::ShelfScroll negative;
    negative.offset = -5;
    negative.Clamp(0, Visible);
    CheckOffset(negative, 0, "负偏移归零");
}

void ZeroDeltaIsIgnored() {
    lume::dynamic_island::ShelfScroll scroll;
    scroll.offset = 2;
    scroll.Wheel(0, 10, Visible);
    CheckOffset(scroll, 2, "零增量不改变位置");
}

}  // namespace

int main() {
    EmptyAndShortListsCannotScroll();
    WheelMovesOneRowPerNotch();
    WheelStopsAtBothEnds();
    CycleWrapsAround();
    ClampAfterListShrinks();
    ZeroDeltaIsIgnored();
    if (failures == 0) std::printf("shelf-scroll: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
