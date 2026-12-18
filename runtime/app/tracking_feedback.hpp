#pragma once
#include "navigation.hpp"
#include "capture/recovery.hpp"
#include <optional>

namespace tg {
// Describes observable pipeline evidence, not a guess about which exact
// game menu is open or whether the player is outside any particular region.
enum class TrackingState {
    inactive, awaiting_capture, capture_waiting, capture_recovering,
    capture_denied, capture_failed, low_detail, locating, unconfirmed,
    minimap, world_map
};
struct TrackingStatus {
    TrackingState state{TrackingState::inactive};
    Backend backend{Backend::automatic};
    double frame_age{-1}; // seconds since newest accepted capture, or -1
};
// Pipeline owns this alongside its Fix under the same generation mutex.
// Pure policy type: the tests can exercise the exact presentation decisions
// without a game window, a capture backend or an assumed desktop state.
class TrackingFeedback {
    bool active_{},low_detail_{};
    double started_{},last_frame_{-1},last_tested_{-1},miss_since_{-1},event_time_{};
    CaptureResult event_{CaptureResult::waiting};
public:
    void activate(bool active,double now) {
        *this=TrackingFeedback{};
        active_=active;started_=now;event_time_=now;
    }
    void capture(CaptureResult result,double t) {
        if(!active_) return;
        // Retain an explicit backend problem until it produces pixels
        // again (short-lived recovery can become ordinary capture waiting).
        if(result!=CaptureResult::waiting || event_==CaptureResult::fresh) {
            if(event_!=result) event_time_=t;
            event_=result;
        }
        if(result==CaptureResult::fresh) last_frame_=t;
    }
    void tested(double t,bool weak,bool aligned) {
        if(!active_ || t<last_tested_) return;
        if(aligned) miss_since_=-1.;
        else if(miss_since_<0 || weak!=low_detail_) miss_since_=t;
        last_tested_=t;low_detail_=weak && !aligned;
    }
    TrackingStatus status(double now,const Fix &fix,Backend backend) const {
        if(!active_) return {};
        double age=last_frame_<0?-1.:std::max(0.,now-last_frame_);
        auto out=[&](TrackingState s) {return TrackingStatus{s,backend,age};};
        if(event_==CaptureResult::denied) return out(TrackingState::capture_denied);
        if(event_==CaptureResult::failed) return out(TrackingState::capture_failed);
        if(event_==CaptureResult::recovering && now-event_time_<=1.)
            return out(TrackingState::capture_recovering);
        if(fix.world.valid() && fix.world_fresh(now)) return out(TrackingState::world_map);
        if(fix.valid(now)) return out(TrackingState::minimap);
        if(age<0) return out(now-started_<.75?TrackingState::awaiting_capture:TrackingState::capture_waiting);
        if(age>.70) return out(TrackingState::capture_waiting);
        if(last_tested_>=0 && now-last_tested_<=.70 && low_detail_ && !fix.world.pending)
            return out(TrackingState::low_detail);
        double since=miss_since_>=0?miss_since_:last_tested_>=0?last_tested_:started_;
        return out(now-since>=2.5?TrackingState::unconfirmed:TrackingState::locating);
    }
};
// Display continuity, never a producer of frames or collection evidence.
inline bool same_content_tick(Fix &f,std::uint64_t epoch,double source,double latest,double now) {
    if(source<0 || source!=latest || source!=f.time || f.epoch!=epoch || f.sleeping ||
       f.local_held || f.world_held || now<source) return false;
    // An accepted GT_GLOBAL also originates in actual pixels. It may
    // stay visible but is never converted to a measured/local fix.
    bool verified=f.pose.status==GT_GLOBAL ||
        (f.pose.status==GT_LOCAL && (f.local_measured || f.heartbeat>=f.time));
    if(!(f.world.valid() && f.world_fresh(now)) && !(verified && f.valid(now))) return false;
    f.heartbeat=now;f.local_measured=false;return true;
}
inline bool hold_minimap(Fix &out,const Fix &old,int misses,bool blank,double t) {
    if(blank || misses<1 || misses>4 || old.pose.status!=GT_LOCAL || old.world.valid() ||
       old.sleeping || out.epoch!=old.epoch || t<old.time || t-old.time>.85) return false;
    out=old;out.local_measured=false;out.local_held=true;out.heartbeat=-1;return true;
}
struct WorldHysteresis {
    unsigned misses{};
    void measured() {misses=0;}
    bool failed() {return ++misses>=4;} // called once per tested map image, not per solver pass
};
// The last independently measured minimap location is a bounded, one-shot
// local search hint after a confirmed full-map excursion. It is NEVER a
// pose to be drawn, extrapolated, or passed to the collection detector.
class MinimapResume {
    static constexpr int side=12;
    std::optional<gt_pose> remembered_;
    std::array<std::int16_t,side*side> terrain_{};
    double measured_{-1},seen_world_{-1};
    bool pending_{},pinned_{};
    static bool quality(const gt_pose &p) {
        return p.status==GT_LOCAL && std::isfinite(p.score) && p.score>=.72 &&
               std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.rotation) &&
               std::isfinite(p.scale) && p.scale>0 && p.layer>=0;
    }
    template<class F> static void samples(F f) {
        for(int j=0;j<side;++j) for(int i=0;i<side;++i) {
            int x=43+14*i,y=43+14*j,r2=(x-120)*(x-120)+(y-120)*(y-120);
            if(r2>=38*38 && r2<=90*90) f(j*side+i,x,y);
        }
    }
    static double luma(const Byte *pixels,double x,double y) {
        int u=int(x),v=int(y);
        double a=x-u,b=y-v;
        auto p=pixels+4*(v*240+u)+1; // normalized BGRA green, as in the detail gate
        return (1-b)*((1-a)*p[0]+a*p[4])+b*((1-a)*p[960]+a*p[964]);
    }
    static double detail(const Byte *pixels,double x,double y) {
        return std::clamp(4*luma(pixels,x,y)-luma(pixels,x-3,y)-luma(pixels,x+3,y)-
                          luma(pixels,x,y-3)-luma(pixels,x,y+3),-160.,160.);
    }
public:
    void reset() {*this=MinimapResume{};}
    void measured(const gt_pose &p,double now,const Byte *pixels) {
        pinned_=pending_=false;seen_world_=-1;
        if(quality(p) && pixels) {
            remembered_=p;measured_=now;
            samples([&](int i,int x,int y) {terrain_[i]=std::int16_t(detail(pixels,x,y));});
        }
        else {remembered_.reset();measured_=-1;}
    }
    void world(double now,bool just_left_static_mini=false) {
        if(seen_world_<0) pinned_=remembered_.has_value() && now>=measured_ && now-measured_<=(just_left_static_mini?60.:2.);
        // A successful world re-registration means a previous attempted
        // close was a pan/zoom, not a minimap. Re-arm the pinned hint.
        pending_=pinned_ && now>=measured_ && now-measured_<=60.;
        seen_world_=now;
    }
    // Call only on a present, textured minimap crop after the full-map
    // solver no longer confirms this frame. A fresh global seed wins.
    std::optional<gt_pose> take(double now,bool has_global=false,bool still_world=false) {
        if(!pending_) return {};
        if(!still_world) pending_=false; // only peek during the first three failed world probes
        if(has_global || !remembered_ || now<seen_world_ || now-seen_world_>.7 ||
           now<measured_ || now-measured_>60.) return {};
        return remembered_;
    }
    bool confirmed(const gt_pose &p,const gt_pose &seed,const Byte *pixels) const {
        if(!pixels || !remembered_ || !quality(p) || p.layer!=seed.layer ||
           std::abs(p.scale-seed.scale)>1e-6 || std::hypot(p.x-seed.x,p.y-seed.y)>24.) return false;
        // After the engine matches the current sample to the absolute atlas,
        // independently compare the same fitted terrain sectors to the last
        // actually seen image. Ignore the avatar/compass and a single flat
        // or obstructed sector rather than interpreting it as a match.
        double a=seed.rotation*std::numbers::pi/180.,b=p.rotation*std::numbers::pi/180.;
        double co=std::cos(a)*seed.scale,si=std::sin(a)*seed.scale;
        double ci=std::cos(b)/p.scale,sk=std::sin(b)/p.scale;
        std::array<double,4> xx{},yy{},xy{};
        std::array<int,4> n{};
        samples([&](int i,int x,int y) {
            double u=seed.x-p.x+(x-120)*co-(y-120)*si,v=seed.y-p.y+(x-120)*si+(y-120)*co;
            double qx=120+u*ci+v*sk,qy=120+v*ci-u*sk;
            if(qx<4 || qx>=235 || qy<4 || qy>=235) return;
            int sector=2*(y>=120)+(x>=120);
            double f=terrain_[i],g=detail(pixels,qx,qy);
            xx[sector]+=f*f;yy[sector]+=g*g;xy[sector]+=f*g;++n[sector];
        });
        int good=0;
        for(int i=0;i<4;++i)
            good+=n[i]>=8 && xx[i]>=110*n[i] && yy[i]>=110*n[i] && xy[i]>=.65*std::sqrt(xx[i]*yy[i]);
        return good>=2;
    }
};
} // namespace tg
