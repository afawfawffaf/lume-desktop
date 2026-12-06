#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>
#include "core/dynamic_island/expanded_layout_data.h"

namespace lume::dynamic_island {
// 本 fork：官方 6 个 widget 之后加入 Shelf（剪贴板与文件架子）。
enum class ExpandedWidget { Music, CalendarWeather, Focus, System, Todos, Clock, Shelf };
inline constexpr std::array<std::string_view,7> ExpandedWidgetIds{
    "music","calendar-weather","focus","system","todos","clock","shelf"};

// ---- 官方区间（取值语义不变）----
inline constexpr unsigned ExpandedLayoutLegacyMaximum=1295;
inline constexpr unsigned ExpandedLayoutClockOffset=1296;
inline constexpr unsigned ExpandedLayoutClockMaximum=ExpandedLayoutClockOffset+2400;
inline constexpr unsigned ExpandedLayoutFiveOffset=ExpandedLayoutClockMaximum+1;
inline constexpr unsigned ExpandedLayoutFiveMaximum=ExpandedLayoutFiveOffset+719;

// ---- 本 fork 新区间：Shelf 与 6 元素 ----
// 这三段用查找表而不是数学秩：前端也存同样的表，两端的编号方式必须
// 一模一样，否则同一个布局会算出不同编码（曾经差过 295）。
// 表本体已下沉到 expanded_layout_data.cpp，本头只保留区间常量与编解码函数。
inline constexpr unsigned ExpandedLayoutShelfOffset=ExpandedLayoutFiveMaximum+1;
inline constexpr unsigned ExpandedLayoutShelfMaximum=ExpandedLayoutShelfOffset+582;
inline constexpr unsigned ExpandedLayoutShelfFiveOffset=ExpandedLayoutShelfMaximum+1;
inline constexpr unsigned ExpandedLayoutShelfFiveMaximum=ExpandedLayoutShelfFiveOffset+1799;
inline constexpr unsigned ExpandedLayoutSixOffset=ExpandedLayoutShelfFiveMaximum+1;
inline constexpr unsigned ExpandedLayoutMaximum=ExpandedLayoutSixOffset+5039;
inline constexpr std::size_t ExpandedLayoutMaximumWidgets=6;

// 本 fork：排列的字典序秩，以及它的逆运算。
//
// 6 元素区间用这两个函数编解码，前端用同样顺序的查找表，两端必然一致。
//
// 权重不能简单用 (k-1-i)!：那只在「取满整个字母表」时成立。
// 一般情况第 i 位的权重是 P(n-i-1, k-i-1)，其中 n 是字母表大小、k 是取几个。
inline constexpr unsigned Factorial(unsigned n) {
    return n <= 1 ? 1 : n * Factorial(n - 1);
}

// 从 m 个里取 j 个的排列数：m! / (m-j)!。j > m 时为 0。
inline unsigned PermutationCount(unsigned m, unsigned j) {
    if (j > m) return 0;
    unsigned result = 1;
    for (unsigned step = 0; step < j; ++step) result *= m - step;
    return result;
}

// 第 position 位的权重。
inline unsigned OrderedWeight(unsigned position, unsigned count, unsigned alphabet) {
    return PermutationCount(alphabet - 1 - position, count - 1 - position);
}

// values 必须取自 0..alphabet-1 且互不相同。返回 false 表示输入非法。
inline bool OrderedRank(const std::vector<unsigned>& values, unsigned alphabet, unsigned& rank) {
    const unsigned count = static_cast<unsigned>(values.size());
    if (count > 6 || alphabet > 7 || count > alphabet) return false;
    rank = 0;
    bool used[8]{};
    for (unsigned index = 0; index < count; ++index) {
        const unsigned value = values[index];
        if (value >= alphabet || used[value]) return false;
        unsigned smaller = 0;
        for (unsigned lower = 0; lower < value; ++lower) if (!used[lower]) ++smaller;
        used[value] = true;
        rank += smaller * OrderedWeight(index, count, alphabet);
    }
    return true;
}

// 把 rank 展开成长度为 count 的排列，元素取自 0..alphabet-1。
inline bool OrderedUnrank(unsigned rank, unsigned count, unsigned alphabet,
    std::vector<unsigned>& values) {
    if (count > 6 || alphabet > 7 || count > alphabet) return false;
    if (rank >= PermutationCount(alphabet, count)) return false;
    values.clear();
    std::vector<unsigned> remaining;
    for (unsigned value = 0; value < alphabet; ++value) remaining.push_back(value);
    for (unsigned index = 0; index < count; ++index) {
        const unsigned weight = OrderedWeight(index, count, alphabet);
        const unsigned digit = rank / weight;
        rank %= weight;
        if (static_cast<std::size_t>(digit) >= remaining.size()) return false;
        values.push_back(remaining[digit]);
        remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(digit));
    }
    return true;
}

inline bool DecodeExpandedLayout(unsigned code, std::vector<ExpandedWidget>& output) {
    if(code>ExpandedLayoutMaximum)return false;

    // 本 fork：Shelf 与 6 元素区间，全部查表。
    if(code>=ExpandedLayoutSixOffset){
        const unsigned index=code-ExpandedLayoutSixOffset;
        if(index>=ExpandedSixCount)return false;
        output.clear();
        for(int i=0;i<6;++i)output.push_back(static_cast<ExpandedWidget>(ExpandedSixPerms[index][i]));
        return true;
    }
    if(code>=ExpandedLayoutShelfFiveOffset){
        const unsigned index=code-ExpandedLayoutShelfFiveOffset;
        if(index>=ExpandedShelfFiveCount)return false;
        output.clear();
        for(int i=0;i<5;++i)output.push_back(static_cast<ExpandedWidget>(ExpandedShelfFivePerms[index][i]));
        return true;
    }
    if(code>=ExpandedLayoutShelfOffset){
        const unsigned index=code-ExpandedLayoutShelfOffset;
        if(index>=ExpandedShelfSmallCount)return false;
        output.clear();
        for(int i=0;i<4;++i){
            const unsigned value=ExpandedShelfSmallPerms[index][i];
            if(value==255)break;
            output.push_back(static_cast<ExpandedWidget>(value));
        }
        return true;
    }
    // ---- 以下为官方解码，逐位保持原样 ----
    if(code>=ExpandedLayoutFiveOffset){
        unsigned rank=code-ExpandedLayoutFiveOffset;
        std::array<unsigned,5> digits{};
        for(int index=4;index>=0;--index){const unsigned radix=6-static_cast<unsigned>(index);digits[index]=rank%radix;rank/=radix;}
        std::vector<ExpandedWidget> remaining{ExpandedWidget::Music,ExpandedWidget::CalendarWeather,ExpandedWidget::Focus,
            ExpandedWidget::System,ExpandedWidget::Todos,ExpandedWidget::Clock},values;
        for(const auto digit:digits){values.push_back(remaining[digit]);remaining.erase(remaining.begin()+digit);}
        output=std::move(values);return true;
    }
    const bool extended=code>=ExpandedLayoutClockOffset;
    const unsigned base=extended?7:6;
    if(extended)code-=ExpandedLayoutClockOffset;
    std::vector<ExpandedWidget> values;unsigned seen=0;
    while(code){
        const unsigned digit=code%base;code/=base;
        if(!digit||values.size()>=4||(seen&(1u<<digit)))return false;
        seen|=1u<<digit;values.insert(values.begin(),static_cast<ExpandedWidget>(digit-1));
    }
    if(extended&&!(seen&(1u<<6)))return false;
    output=std::move(values);return true;
}

inline unsigned EncodeExpandedLayout(const std::vector<ExpandedWidget>& values) {
    if(values.size()>ExpandedLayoutMaximumWidgets)return ExpandedLayoutMaximum+1;
    unsigned seen=0;
    for(const auto value:values){
        const auto id=static_cast<unsigned>(value);
        if(id>=ExpandedWidgetIds.size()||(seen&(1u<<id)))return ExpandedLayoutMaximum+1;
        seen|=1u<<id;
    }
    const bool shelf=(seen&(1u<<static_cast<unsigned>(ExpandedWidget::Shelf)))!=0;

    // 本 fork：三段查表，与前端的表逐行相同。
    std::vector<unsigned> ids;
    for(const auto value:values)ids.push_back(static_cast<unsigned>(value));
    if(values.size()==6){
        for(unsigned index=0;index<ExpandedSixCount;++index){
            bool match=true;
            for(int i=0;i<6;++i)if(ExpandedSixPerms[index][i]!=ids[static_cast<std::size_t>(i)]){match=false;break;}
            if(match)return ExpandedLayoutSixOffset+index;
        }
        return ExpandedLayoutMaximum+1;
    }
    if(shelf){
        if(values.size()==5){
            for(unsigned index=0;index<ExpandedShelfFiveCount;++index){
                bool match=true;
                for(int i=0;i<5;++i)if(ExpandedShelfFivePerms[index][i]!=ids[static_cast<std::size_t>(i)]){match=false;break;}
                if(match)return ExpandedLayoutShelfFiveOffset+index;
            }
            return ExpandedLayoutMaximum+1;
        }
        for(unsigned index=0;index<ExpandedShelfSmallCount;++index){
            bool match=true;unsigned count=0;
            for(int i=0;i<4;++i){
                const unsigned table=ExpandedShelfSmallPerms[index][i];
                if(table==255)break;
                if(count>=ids.size()||table!=ids[count]){match=false;break;}
                ++count;
            }
            if(match&&count==ids.size())return ExpandedLayoutShelfOffset+index;
        }
        return ExpandedLayoutMaximum+1;
    }

    if(values.size()==5){
        unsigned rank=0,used=0,index=0;
        for(const auto value:values){
            const auto id=static_cast<unsigned>(value);unsigned digit=0;
            for(unsigned lower=0;lower<id;++lower)if(!(used&(1u<<lower)))++digit;
            rank=rank*(6-index++)+digit;used|=1u<<id;
        }
        return ExpandedLayoutFiveOffset+rank;
    }
    const bool extended=(seen&(1u<<static_cast<unsigned>(ExpandedWidget::Clock)))!=0;
    unsigned code=0;
    for(const auto value:values)code=code*(extended?7:6)+static_cast<unsigned>(value)+1;
    return code+(extended?ExpandedLayoutClockOffset:0);
}

inline bool HasExpandedWidget(const std::vector<ExpandedWidget>& values,ExpandedWidget value) {
    for(const auto item:values)if(item==value)return true;return false;
}

// 剪贴板列表的滚动位置。卡片一次显示 `visible` 行，共 `total` 条记录。
// 滚轮和点击滚动条共用这一条规则，两处才不会各自算一套：
//  - 结果永远落在 [0, total-visible]，滚到底/到顶就停住
//  - total 不足以滚动时结果恒为 0，不会留下一个越界的旧值
// 藏在一个小参数化的头里，是为了让测试能直接调它而不必构造整扇窗口。
struct ShelfScroll {
    int offset = 0;

    // 把当前位置夹进合法范围。记录数变少（删除、清空）之后也要调用。
    void Clamp(int total, int visible) {
        const int last = total > visible ? total - visible : 0;
        if (offset < 0) offset = 0;
        else if (offset > last) offset = last;
    }
    // 滚轮：delta 是 Win32 的滚轮增量，负值朝下（更旧）。
    // 一格滚轮走一行，来回都对称。
    void Wheel(int delta, int total, int visible) {
        if (delta == 0) return;
        offset += delta < 0 ? 1 : -1;
        Clamp(total, visible);
    }
    // 点击滚动条：往后一行，到底回开头，方便反复循环翻看。
    void Cycle(int total, int visible) {
        if (total <= visible) { offset = 0; return; }
        Clamp(total, visible);
        const int last = total - visible;
        offset = offset >= last ? 0 : offset + 1;
    }
};

}
