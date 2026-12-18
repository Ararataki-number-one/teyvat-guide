#pragma once
#include "series.hpp"

namespace tg {
inline constexpr std::size_t official_pin_limit=16384;
// Optional, passive display data. Missing is not an error. Any malformed
// entry rejects the complete layer without affecting the route or its vault.
std::vector<Point> load_official_collectibles(const Series&,const gt_map_info&);
}
