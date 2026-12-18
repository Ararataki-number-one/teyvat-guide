#pragma once
#include <array>
#include <string_view>

namespace tg {
// Stable original enum values. “other” is a valid manual point, not a classifier.
enum class Kind { unknown, chest, oculus, investigate, wingdrop, button,
                  blueprint, mora, spincrystal, other };
inline constexpr std::array<std::string_view,10> kind_names{
    "", "chest","oculus","investigate","wingdrop","button","blueprint","mora","spincrystal","other"};
inline constexpr std::array<std::wstring_view,10> kind_titles{
    L"未知",L"宝箱",L"神瞳",L"调查",L"影生翼滴",L"纽扣",L"枪械蓝图",L"摩拉",L"玉帛",L"其他"};
constexpr Kind kind_of(std::string_view text) {
    for(std::size_t i=1;i<kind_names.size();++i)
        if(text==kind_names[i]) return static_cast<Kind>(i);
    return Kind::unknown;
}
inline std::wstring_view kind_title(Kind kind) {
    auto i=static_cast<std::size_t>(kind);
    return kind_titles[i<kind_titles.size()?i:0];
}
} // namespace tg

