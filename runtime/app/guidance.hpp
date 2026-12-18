#pragma once
#include "route_index.hpp"
#include "series_navigation.hpp"
#include <optional>

namespace tg {

// This is an advisory display model, not detector evidence. In particular
// the larger 55 m reference radius never changes Target::valid() (25 m).
inline constexpr double point_reference_m=55.,teleport_distance_m=110.;
inline bool point_reference(const Target &t) {
    return t.index>=0 && t.distance>=0 && t.distance<=point_reference_m;
}
inline bool same_segment(const Waypoint &a,const Waypoint &b) {
    return a.segment==b.segment && a.same_space(b);
}

// A small, time-bounded polyline built at navigation edits, never on a camera
// tick. Its AABB tree cannot return the next leg: those samples are not in it.
// RouteIndex keeps spans; keep the backing vector and target address stable.
class ActiveLeg {
    std::vector<Waypoint> path_;
    std::optional<RouteIndex> index_;
    const Point *target_{};
    const Teleport *anchor_{};
    bool direction_only_{};
    std::uint64_t revision_{};
    const Route *route_{};
    int ordinal_{-1};
    size_t recorded_begin_{},recorded_end_{},first_source_{};
public:
    ActiveLeg()=default;
    ActiveLeg(const ActiveLeg&)=delete;
    ActiveLeg& operator=(const ActiveLeg&)=delete;
    bool recorded_edges() const {return recorded_end_>recorded_begin_+1;}
    bool recorded_edge(size_t endpoint) const {return endpoint>recorded_begin_ && endpoint<recorded_end_;}
    const Waypoint *recorded_pair(size_t endpoint) const {
        // Raw archive samples, not the active display model's endpoint with
        // the same XY as a point. In particular keep original times/segments.
        if(!recorded_edge(endpoint)) return nullptr;
        return &route_->waypoints[first_source_+endpoint-recorded_begin_-1];
    }
    const auto &path() const {return path_;}
    const Point *target() const {return target_;}
    const Teleport *anchor() const {return anchor_;}
    bool direction_only() const {return direction_only_;}
    RouteSlice slice(const gt_pose &pose,double radius) const {
        return index_?index_->slice(0,pose,radius):RouteSlice{};
    }
    bool refresh(const SeriesNavigation &s) {
        auto &r=s.route();
        auto &nav=s.navigation();
        const int n=nav.index();
        if(route_==&r && ordinal_==n && revision_==s.revision()) return false;
        revision_=s.revision();route_=&r;ordinal_=n;
        index_.reset();path_.clear();direction_only_=false;
        target_=nullptr;anchor_=nullptr;recorded_begin_=recorded_end_=0;
        if(n<0) return true;
        const Point &p=r.points[n];
        target_=&p;
        if(auto a=r.teleport_for(p.segment);a && a->same_space(p)) anchor_=a;
        // F10 resolves a leg but does not collect the item. After a manual
        // jump, unvisited intermediate points must not move the lower bound.
        const Point *prev=nullptr;
        for(int i=n-1;i>=0;--i) {
            const Point &q=r.points[i];
            if(!same_segment(p,q) || q.t>p.t) break;
            if(nav.state(i)!=0) {prev=&q;break;}
        }
        const auto &w=r.waypoints;
        auto at=[&](double t) {
            return std::upper_bound(w.begin(),w.end(),t,[](double time,const Waypoint &a){return time<a.t;});
        };
        auto end=at(p.t),begin=end;
        auto lower=prev?at(prev->t):w.begin();
        // Select only the contiguous matching run ending at/before p.t.
        // A layer / realm boundary or reused segment ID breaks continuity.
        while(begin!=lower && same_segment(*(begin-1),p)) --begin;
        if(prev && begin!=lower) prev=nullptr;
        const bool recorded=begin!=end;
        path_.reserve(static_cast<std::size_t>(end-begin)+2);
        if(prev) path_.push_back(*prev);
        else if(!recorded && anchor_) {
            // E.g. P02 #2 precedes the first sample of its segment. Never
            // look ahead at that coordinate. Only suggest a dashed bearing
            // from this segment's known anchor, never from a different P.
            auto entry=static_cast<const Waypoint&>(*anchor_);
            entry.t=std::min(entry.t,p.t);
            path_.push_back(entry);
        }
        first_source_=static_cast<size_t>(begin-w.begin());
        recorded_begin_=path_.size();path_.insert(path_.end(),begin,end);recorded_end_=path_.size();
        direction_only_=!recorded;
        if(path_.empty() || path_.back().x!=p.x || path_.back().y!=p.y)
            path_.push_back(p);
        else path_.back()=p;
        if(path_.size()>1) index_.emplace(std::span<const Waypoint>(path_),std::span<const Point>(&p,1));
        return true;
    }
};

// Arrival is latched for this segment, including subsequent F9/F10 presses.
// Only a recent measured fix may dismiss an anchor, never dead reckoning,
// a previous-segment sample, or the passage of a fixed number of seconds.
class TeleportStage {
    const Point *previous_{};
    const Route *route_{};
    double last_time_{-1};
    double locked_x_{},locked_y_{};
    std::uint64_t epoch_{};
    bool anchored_{},request_{},crossing_{};
public:
    bool anchored() const {return anchored_;}
    bool requested() const {return request_ && !anchored_;}
    void update(const Route &r,const ActiveLeg &leg,const Fix &fix,double now,double ppm) {
        const auto *p=leg.target();
        const auto *a=leg.anchor();
        if(previous_!=p || route_!=&r) {
            const bool same=previous_ && p && route_==&r && same_segment(*previous_,*p);
            if(!same) {
                crossing_=previous_ && p;
                anchored_=false;
                // At startup, an actual local map is useful even before
                // the first fix. Without it, do not imply a known anchor.
                request_=p && (crossing_ || a);
            }
            route_=&r;previous_=p;
        }
        if(!p || !fix.valid(now) || !(ppm>0) || !std::isfinite(ppm) ||
           !std::isfinite(fix.pose.score) || fix.pose.score<.75 ||
           (fix.epoch==epoch_ && fix.time<=last_time_)) return;
        last_time_=fix.time;epoch_=fix.epoch;
        const auto &pose=fix.pose;
        if(pose.layer!=p->layer) {anchored_=false;request_=true;return;}
        auto meters=[&](const Waypoint &q){return std::hypot(pose.x-q.x,pose.y-q.y)/ppm;};
        const double distance=meters(*p);
        if(anchored_) {
            // Hysteresis: a long first walk from the anchor is normal.
            // Re-arm only on a genuine departure, not on every update at
            // 111 m, or at an F9 that moves the target but not the player.
            if(distance<=155. || (a && meters(*a)<=65.) ||
               std::hypot(pose.x-locked_x_,pose.y-locked_y_)<=75.*ppm ||
               leg.slice(pose,55.*ppm).edge_count) return;
            anchored_=false;
        }
        bool arrived=distance<=point_reference_m || (a && meters(*a)<=24.);
        // The player can enter from another nearby position. A true
        // recorded edge within 18 m is evidence; a dashed hint never is.
        if(!arrived && !leg.direction_only()) arrived=leg.slice(pose,18.*ppm).edge_count!=0;
        if(arrived) {
            locked_x_=pose.x;locked_y_=pose.y;
            anchored_=true;request_=crossing_=false;return;
        }
        request_=crossing_ || distance>teleport_distance_m;
    }
};

} // namespace tg
