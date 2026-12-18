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
    // Motion is for display only; measured_time/epoch always identify the
    // source pixels and never advance when producing a render transform.
    double vx{},vy{},vs{},measured_time{-1};
    std::uint64_t epoch{};
    bool local_fit{};
    void freeze_motion() noexcept {vx=vy=vs=0;}
    bool valid() const {
        return !pending && layer>=0 && width>0 && height>0 && scale>0 && std::isfinite(scale) &&
               std::isfinite(x) && std::isfinite(y) && (inliers>=6 || (score>=.65 && score<=1.000001)) && confirmed>=8;
    }
    void motion_from(const WorldView &p,bool consecutive,bool stationary) {
        freeze_motion();
        const double dt=measured_time-p.measured_time;
        if(!consecutive || stationary || settled || !valid() || !p.valid() ||
           !local_fit || !p.local_fit || layer!=p.layer || epoch!=p.epoch ||
           width!=p.width || height!=p.height || !std::isfinite(dt) ||
           p.measured_time<0 || dt<.008 || dt>.10) return;
        const double dx=(x-p.x)/dt,dy=(y-p.y)/dt,dlog=std::log(scale/p.scale)/dt;
        if(!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dlog)) return;
        vx=std::clamp(dx,-4000.*scale,4000.*scale);
        vy=std::clamp(dy,-4000.*scale,4000.*scale);
        vs=std::clamp(dlog,-3.5,3.5);
    }
    WorldView extrapolate(double now) const {
        auto r=*this;
        const double age=now-measured_time;
        if(!valid() || !local_fit || settled || measured_time<0 || !std::isfinite(age) ||
           age<=0 || age>.060 || (vx==0 && vy==0 && vs==0) || !std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vs)) return r;
        // A very short forward lead first, then smoothly return to the
        // last measurement if the producer stalls. Never integrate twice.
        const double lead=age<=.028?age:.028*std::max(0.,1.-(age-.028)/.032);
        r.x+=vx*lead;r.y+=vy*lead;r.scale=std::clamp(scale*std::exp(vs*lead),.05,20.);
        return r.valid()?r:*this;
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
