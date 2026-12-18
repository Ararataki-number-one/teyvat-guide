#pragma once
#include "../../core/map/image.hpp"
#include <array>

namespace tg {
struct WorldView {
    static constexpr int cols=12,rows=8;
    std::array<gt::byte,cols*rows> visible{};
    double x{},y{},scale{}; // atlas position of client center, GMAP px / client px
    double score{}; // independent normalized photometric proof
    int width{},height{},layer{-1},inliers{},confirmed{};
    bool settled{}; // four consecutively measured, essentially stationary views
    bool pending{}; // stale registration cleared during a large view change
    bool valid() const {
        return !pending && layer>=0 && width>0 && height>0 && scale>0 && std::isfinite(scale) &&
               std::isfinite(x) && std::isfinite(y) && (inliers>=6 || (score>=.65 && score<=1.000001)) && confirmed>=8;
    }
    bool fresh(double time,double now) const {return (valid() || pending) && time<=now && now-time<=.65;}
    double sx(double wx) const {return (wx-x)/scale+(width-1)*.5;}
    double sy(double wy) const {return (wy-y)/scale+(height-1)*.5;}
    bool contains(double u,double v) const {
        return u>=0 && v>=0 && u<width && v<height &&
               visible[int(v*rows/height)*cols+int(u*cols/width)];
    }
    bool operator==(const WorldView &) const=default;
};
} // namespace tg
