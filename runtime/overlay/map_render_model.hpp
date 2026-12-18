#pragma once
#include "app/guidance.hpp"

namespace tg::hud {
// Capture normalizes the stock minimap to 240 px before tracking.
// Projection is the inverse of pose.scale (atlas px / normalized px).
struct MiniProjection {
    double center{},radius{},cx{},cy{},c{},s{},atlas_radius{};
    explicit MiniProjection(const gt_pose &pose,int diameter,int surface)
        :center(surface*.5),radius(diameter*.455),cx(pose.x),cy(pose.y) {
        const auto r=pose.rotation*std::numbers::pi/180.;
        const auto f=diameter/(240.*pose.scale);
        c=f*std::cos(r);s=f*std::sin(r);atlas_radius=109.2*pose.scale;
    }
    XY offset(const Waypoint &p) const {
        const double x=p.x-cx,y=p.y-cy;
        return {x*c+y*s,y*c-x*s};
    }
    XY project(const Waypoint &p) const {auto d=offset(p);return {d.x+center,d.y+center};}
    XY edge(XY d,double inset=10.) const {
        const auto n=std::hypot(d.x,d.y);
        const auto f=n>0?std::max(0.,radius-inset)/n:0.;
        return {d.x*f,d.y*f};
    }
};

inline constexpr int official_world_limit=160,official_mini_limit=24;
// UI cutoff in the fit's normalized atlas-px / 256-crop-px scale.
// Compare in client units using exactly the same multiplication/division
// as capture so an exact 4.2 fix enters the aggregation branch.
inline bool world_aggregate_zoom(const WorldView &v) {
    const int crop_width=bigmap_crop(v.width,v.height).w;
    return crop_width>0 && v.scale>=4.2*big_side/crop_width;
}
template<class T,int capacity> struct Nearest {
    std::array<T,capacity> items{};
    int count{};
    void add(const T &item) {
        int at=count;
        if(at==capacity) {
            if(items[at-1].distance2<=item.distance2) return;
            --at;
        } else ++count;
        while(at && items[at-1].distance2>item.distance2) {
            items[at]=items[at-1];--at;
        }
        items[at]=item;
    }
};

// Display-only suggestion. Choose the closest actual leg segment in a
// bounded radius, otherwise the endpoint (which is still on this leg).
// Strictly above 10 m only. Never draw across a layer or a teleport.
inline std::optional<Waypoint> lead_in(const ActiveLeg &leg,const gt_pose &pose,
                                        double ppm,double viewport_radius,bool teleport) {
    const auto *target=leg.target();
    if(teleport || !target || target->layer!=pose.layer ||
       (pose.status!=GT_LOCAL && pose.status!=GT_GLOBAL) || !(ppm>0) ||
       !std::isfinite(ppm) || !std::isfinite(pose.x) || !std::isfinite(pose.y)) return {};
    auto slice=leg.slice(pose,std::max(viewport_radius,110.*ppm));
    Waypoint best=*target;
    double best_d=std::hypot(best.x-pose.x,best.y-pose.y);
    for(int k=0;k<slice.edge_count;++k) {
        const auto &a=leg.path()[slice.edges[k]-1],&b=leg.path()[slice.edges[k]];
        const double dx=b.x-a.x,dy=b.y-a.y,n=dx*dx+dy*dy;
        if(n<=1e-12) continue;
        const double t=std::clamp(((pose.x-a.x)*dx+(pose.y-a.y)*dy)/n,0.,1.);
        const auto x=a.x+t*dx,y=a.y+t*dy,d=std::hypot(x-pose.x,y-pose.y);
        if(d<best_d) {best=a;best.x=x;best.y=y;best_d=d;}
    }
    return best_d>10.*ppm?std::optional<Waypoint>{best}:std::nullopt;
}
struct Bounds {double left,top,right,bottom;};
inline bool clip_box(XY &a,XY &b,Bounds w) {
    const double dx=b.x-a.x,dy=b.y-a.y;
    double l=0.,r=1.;
    auto boundary=[&](double p,double q) {
        if(p==0) return q>=0;
        double t=q/p;
        if(p<0) l=std::max(l,t); else r=std::min(r,t);
        return l<=r;
    };
    if(!boundary(-dx,a.x-w.left) || !boundary(dx,w.right-a.x) ||
       !boundary(-dy,a.y-w.top) || !boundary(dy,w.bottom-a.y)) return false;
    b={a.x+r*dx,a.y+r*dy};a={a.x+l*dx,a.y+l*dy};
    return true;
}
// Keep recorded edges, including long segments crossing the viewport, on
// positively identified map cells only. Wide horizontal runs avoid drawing
// artificial cell seams on ordinary north-up projections.
template<class Emit>
void world_stroke(const WorldView &v,XY a,XY b,Emit emit) {
    if(!v.valid() || !clip_box(a,b,{0.,0.,double(v.width),double(v.height)})) return;
    const double w=double(v.width)/WorldView::cols,h=double(v.height)/WorldView::rows;
    const int first=std::clamp(int(std::min(a.y,b.y)/h),0,WorldView::rows-1);
    const int last=std::clamp(int(std::max(a.y,b.y)/h),0,WorldView::rows-1);
    for(int j=first;j<=last;++j)
        for(int i=0;i<WorldView::cols;) {
            const auto k=j*WorldView::cols;
            if(!v.visible[k+i]) {++i;continue;}
            auto left=i++;
            while(i<WorldView::cols && v.visible[k+i]) ++i;
            auto u=a,t=b;
            if(clip_box(u,t,{left*w,j*h,i*w,(j+1)*h}) &&
               (std::abs(u.x-t.x)>1e-4 || std::abs(u.y-t.y)>1e-4)) emit(u,t);
        }
}
} // namespace tg::hud
