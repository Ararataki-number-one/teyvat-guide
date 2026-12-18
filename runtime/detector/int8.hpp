#pragma once
#include "capture/frame.hpp"
#include <filesystem>
#include <string_view>

namespace tg {
inline bool is_white(const Byte *p) {
    int lo=std::min({p[0],p[1],p[2]}),hi=std::max({p[0],p[1],p[2]});
    return lo>=190 && hi-lo<=52;
}
inline bool is_gold(const Byte *p) {
    return p[2]>=176 && p[1]>=120 && int(p[2])+20>=p[1] && p[1]>=int(p[0])+34;
}
struct BgraCrop {
    const Byte *data{};
    int w{},h{},stride{};
    const Byte *at(int x,int y) const {return data+y*stride+x*4;}
};
using Features=std::array<std::int8_t,16>;
inline constexpr std::array<std::string_view,16> feature_names{
    "white","gold","dark","edge_x","edge_y","chroma","bright","mean_y",
    "left_ink","mid_ink","right_ink","top_ink","mid_y_ink","bottom_ink","ink_rows","ink_cols"};
Features features(BgraCrop roi);
struct Head {
    std::int32_t bias{},threshold{};
    Features weights{};
    std::int32_t score(const Features &input) const noexcept {
        auto out=bias;
        for(std::size_t i=0;i<input.size();++i) out+=weights[i]*input[i];
        return out; // |out| <= 1,000,000 + 16*127*127
    }
    bool accepts(const Features &input) const noexcept {return score(input)>=threshold;}
};
struct Model {
    Head interaction,loot;
    static Model read(const std::filesystem::path &path);
    static Model builtin();
};
} // namespace tg
