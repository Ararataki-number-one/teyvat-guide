#pragma once
#include "storage/route.hpp"
#include "storage/progress.hpp"
#include "detector/detector.hpp"
#include "capture/world_frame.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>

namespace tg {
enum class Theme {itto,minimal};
inline double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Count only visible foreground time. Waiting for the game is not a preview.
struct PreviewTime {
    double remaining{5.},last{-1.};
    bool update(double now,bool visible) {
        if(visible && last>=0 && now>=last) remaining-=now-last;
        last=visible?now:-1.;
        return remaining<=0.;
    }
};
struct Fix {
    gt_pose pose{NAN,NAN,NAN,0,1,0,-1,GT_LOST};
    double time{},vx{},vy{};
    std::uint64_t epoch{};
    double view_yaw{NAN},view_confidence{};
    bool sleeping{};
    WorldView world{};
    // time is always the pixel/source time of the pose, never a UI clock.
    double heartbeat{-1}; // WGC S_FALSE, specifically attested for time
    bool local_measured{},local_held{},world_held{};
    bool world_fresh(double now) const {return world.fresh(std::max(time,heartbeat),now);}
    bool valid(double now) const {
        return (pose.status==GT_LOCAL || pose.status==GT_GLOBAL) &&
               now>=std::max(time,heartbeat) && now-std::max(time,heartbeat)<=(local_held?.85:1.05) && std::isfinite(pose.x) && std::isfinite(pose.y);
    }
    gt_pose extrapolate(double now) const {
        auto result=pose;
        if(!valid(now)) { result.status=GT_LOST; return result; }
        // Identical WGC content has not moved. Never forward-project a
        // static frame; actual short misses use at most 200 ms of motion.
        double dt=heartbeat>=time?0.:std::clamp(now-time,0.,.2);
        result.x+=vx*dt; result.y+=vy*dt;
        return result;
    }
};
inline Target target_for(const Route &route,int index,const gt_pose &pose,double ppm) {
    if(index<0 || index>=int(route.points.size()) || pose.status==GT_LOST || !(ppm>0)) return {};
    auto &p=route.points[index];
    if(p.layer!=pose.layer) return {};
    double dx=p.x-pose.x,dy=p.y-pose.y,a=pose.rotation*std::numbers::pi/180.;
    if(!(pose.scale>0) || !std::isfinite(a)) return {};
    return {index,kind_of(p.kind),std::hypot(dx,dy)/ppm,
            120+(std::cos(a)*dx+std::sin(a)*dy)/pose.scale,
            120+(-std::sin(a)*dx+std::cos(a)*dy)/pose.scale};
}
inline bool auto_fix(const Fix &f,double now) {
    return f.local_measured && !f.sleeping && !f.local_held && !f.world_held && f.heartbeat<f.time &&
           f.valid(now) && now>=f.time && now<=f.time+.40 &&
           f.pose.status==GT_LOCAL && std::isfinite(f.pose.score) && f.pose.score>=.74;
}
struct CaptureIntent {
    int index{-1};
    bool auto_mark{};
    std::uint64_t revision{};
    AutoMarkMode mode{AutoMarkMode::all}; // legacy explicit bool=true enables all
    bool wants_aux(const Target &target) const {
        return auto_mark && enabled_for(mode,target.kind) && index==target.index && target.valid();
    }
    bool matches(const CaptureFrame &frame,const Target &target) const {
        return wants_aux(target) && frame.aux_fresh && frame.aux_target==index && revision==frame.gate;
    }
};
// Advisory only. No path from a pass-by event to a progress write.
class PassBy {
    int index_{-1};
    bool entered_{};
    double last_{-1};
public:
    void reset() noexcept {index_=-1;entered_=false;last_=-1;}
    bool update(Target t,double now) {
        if(t.index<0 || !(t.distance>=0) || !std::isfinite(t.distance) || !std::isfinite(now)) {
            reset();return false;
        }
        if(index_!=t.index || now<last_ || now-last_>.75) entered_=false;
        index_=t.index;last_=now;
        if(t.distance<8.) entered_=true;
        if(entered_ && t.distance>20.) {entered_=false;return true;}
        return false;
    }
};
struct XY { double x{},y{}; };
inline XY map_offset(const gt_pose &pose,const Waypoint &p,double pixels) {
    double s=pixels/(240.*pose.scale),a=pose.rotation*std::numbers::pi/180.;
    double dx=(p.x-pose.x)*s,dy=(p.y-pose.y)*s;
    return {std::cos(a)*dx+std::sin(a)*dy,-std::sin(a)*dx+std::cos(a)*dy};
}
// Clip in local minimap coordinates. No chords across segment changes.
inline bool clip_circle(XY &a,XY &b,double r) {
    double x=b.x-a.x,y=b.y-a.y,d=x*x+y*y;
    if(d<1e-9) return false;
    double k=x*a.x+y*a.y,discr=k*k-d*(a.x*a.x+a.y*a.y-r*r);
    if(discr<0) return false;
    double lo=std::max(0.,(-k-std::sqrt(discr))/d);
    double hi=std::min(1.,(-k+std::sqrt(discr))/d);
    if(hi<=lo) return false;
    b={a.x+x*hi,a.y+y*hi}; a={a.x+x*lo,a.y+y*lo}; return true;
}
class Navigation {
    const Route &route_;
    Progress &progress_;
    int index_{-1},undo_index_{-1},undo_focus_{-1},old_state_{};
    double undo_until_{};
    int completed_{},skipped_{};
    std::array<int,kind_names.size()> remaining_by_kind_{},skipped_by_kind_{};
    std::vector<int> uncollected_; // includes skips, in original point order
    void recount() {
        completed_=skipped_=0;uncollected_.clear();remaining_by_kind_.fill(0);skipped_by_kind_.fill(0);
        for(int i=0;i<int(route_.points.size());++i) {
            auto &p=route_.points[i];
            int value=progress_.state(p.id);
            if(value==1) ++completed_;
            else {
                skipped_+=value==2;uncollected_.push_back(i);
                auto k=std::size_t(kind_of(p.kind));
                ++remaining_by_kind_[k];skipped_by_kind_[k]+=value==2;
            }
        }
    }
    void advance(int start=0) {
        index_=-1;
        int count=int(route_.points.size());
        for(int i=0;i<count;++i) {
            auto j=(start+i)%count;
            if(!state(j)) {index_=j;break;}
        }
    }
public:
    Navigation(const Route &route,Progress &progress):route_(route),progress_(progress) {
        uncollected_.reserve(route_.points.size());recount();advance();
    }
    void refresh() {
        undo_index_=-1;recount();
        if(index_<0 || state(index_)==1) advance();
    }
    int state(int i) const {return progress_.state(route_.points.at(i).id);}
    int completed() const {return completed_;}
    int skipped() const {return skipped_;}
    int remaining() const {return int(uncollected_.size());}
    bool cleared() const {return !route_.points.empty() && !remaining();}
    const auto &pending() const {return uncollected_;}
    const auto &skipped_counts() const {return skipped_by_kind_;}
    const auto &counts() const {return remaining_by_kind_;}
    int index() const {return index_;}
    bool can_undo(double now) const {return undo_index_>=0 && now<undo_until_;}
    bool jump(int i) {
        if(i<0 || i>=int(route_.points.size()) || state(i)==1) return false;
        index_=i;return true;
    }
    bool step(int direction) {
        if(uncollected_.empty()) return false;
        auto it=std::lower_bound(uncollected_.begin(),uncollected_.end(),index_);
        if(direction>0) {
            if(it!=uncollected_.end() && *it==index_) ++it;
            if(it==uncollected_.end()) it=uncollected_.begin();
        } else {
            if(it==uncollected_.begin()) it=uncollected_.end();
            --it;
        }
        return jump(*it);
    }
    bool mark(int value,double now) {
        if(index_<0 || (value!=1 && value!=2)) return false;
        int old=state(index_);
        if(old==value) {advance(index_+1);return false;}
        progress_.set(route_.points[index_].id,value,true);
        old_state_=old;undo_focus_=index_;undo_index_=index_;undo_until_=now+4.;
        recount();advance(index_+1);return true;
    }
    bool toggle_at(int i,int expected,double now,bool undoable) {
        if(i<0 || i>=int(route_.points.size()) || state(i)!=expected) return false;
        const auto value=expected==1?0:1;
        progress_.set(route_.points[i].id,value,true);
        undo_index_=undoable?i:-1;undo_focus_=index_;old_state_=expected;undo_until_=now+4.;
        recount();
        if(index_==i && value==1) advance(i+1);
        else if(index_<0 && value==0) index_=i;
        return true;
    }
    bool undo(double now) {
        if(!can_undo(now)) return false;
        progress_.set(route_.points[undo_index_].id,old_state_,true);
        index_=undo_focus_;undo_index_=-1;recount();
        if(index_>=0 && state(index_)==1) advance();
        return true;
    }
    void bulk(bool complete) {
        std::vector<std::string> ids;
        ids.reserve(route_.points.size());
        for(auto &p:route_.points) ids.push_back(p.id);
        progress_.replace(ids,complete?1:0);
        undo_index_=-1;recount();advance();
    }
};
} // namespace tg
