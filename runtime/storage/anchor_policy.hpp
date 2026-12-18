#pragma once
#include <string_view>
namespace tg {
inline constexpr std::string_view V3_ROUTE_KEYS="a092fca18784f7b5e9a00c3563baf2626995063c5fa93574234d4aba366b169c";
inline constexpr std::string_view V4_ROUTE_KEYS="7f43b12b7163f5ac5411827543eb1c5235adc8626a62ec37845f206cc2a1b66e";
inline bool pinned_set(std::string_view digest,double scale) {
    return (digest==V3_ROUTE_KEYS && scale==1.43) || (digest==V4_ROUTE_KEYS && scale==1.46);
}
} // namespace tg
