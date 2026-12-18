#pragma once
#include "../api/gtrack_c_api.h"
#include "../map/gmap.hpp"
#include <memory>

namespace gt {
// Registration for a *view*, never a player position. Shares no motion or
// minimap state. GMAP source pixels per image pixel, y grows south.
class BigMap {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    BigMap(const std::filesystem::path &path,int layer);
    ~BigMap();
    void reset() noexcept;
    gt_bigmap_pose track(const byte *pixels,int w,int h,int stride,int fmt,double time,int flags);
};
}
