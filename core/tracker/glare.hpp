#pragma once

#include "preprocess.hpp"
#include <array>
#include <cstdint>

namespace gt::glare {

// A veiled minimap can have a small registration error between the ROI's
// nominal center and the actual player pointer. Estimate the displacement
// from the observed silhouette, never from a map coordinate, filename,
// nominal heading, matching score or a previously accepted position.
struct Shift {
    double x{}, y{};
    bool measured{};
    explicit operator bool() const { return measured; }
};
inline Shift player_shift(const Frame &frame,double scale,double angle) {
    constexpr int max_r=48, capacity=(2*max_r+1)*(2*max_r+1);
    const int r=std::min(frame.w,frame.h)/8, side=2*r+1;
    if(frame.channels<3 || r<8 || r>max_r) return {};
    const int cx=frame.w/2,cy=frame.h/2;
    std::array<byte,capacity> cyan;
    std::array<std::uint16_t,capacity> todo;
    int all=0;
    for(int y=-r;y<=r;++y) for(int x=-r;x<=r;++x) {
        auto &v=cyan[(y+r)*side+x+r];
        v=byte(x*x+y*y<=r*r && frame.cyan(frame.pixel(cx+x,cy+y)));
        all+=v;
    }
    const int root=r*side+r;
    if(!cyan[root]) return {};
    todo[0]=std::uint16_t(root);
    cyan[root]=0;
    int n=1,sx=0,sy=0;
    for(int i=0;i<n;++i) {
        const int k=todo[i],x=k%side-r,y=k/side-r;
        // Touching the boundary makes both area and centroid unreliable.
        if(x*x+y*y>=(r-1)*(r-1)) return {};
        sx+=x;sy+=y;
        for(int d:{-side,-1,1,side}) if(cyan[k+d]) {
            cyan[k+d]=0;
            todo[n++]=std::uint16_t(k+d);
        }
    }
    if(n<r*r/6 || n>r*r || all-n>n/10) return {};
    const double mx=double(sx)/n,my=double(sy)/n;
    const double distance=std::hypot(mx,my);
    // Small centering noise, co-op markers and large displacements must
    // not move the pose. The world cap is below the local search radius.
    if(distance>.20*r || scale*distance>7.) return {};
    double u=0,v=0,mass=0;
    for(int i=0;i<n;++i) {
        double x=todo[i]%side-r-mx,y=todo[i]/side-r-my,d=x*x+y*y;
        u+=x*(x*x-3*y*y); v+=y*(3*x*x-y*y);
        mass+=d*std::sqrt(d);
    }
    // The normalized third moment tests triangularity independently of yaw.
    if(mass<=0 || std::hypot(u,v)<.32*mass) return {};
    const double c=scale*std::cos(radians(angle)),s=scale*std::sin(radians(angle));
    if(distance<1.) return {0.,0.,true};
    return {c*mx-s*my,s*mx+c*my,true};
}

struct Moment {
    double a{},b{},aa{},bb{},ab{};
    int n{};
    void add(double x,double y) {
        ++n;a+=x;b+=y;aa+=x*x;bb+=y*y;ab+=x*y;
    }
    double ncc() const {
        double da=n*aa-a*a,db=n*bb-b*b;
        if(n<32 || da<4.*n*n || db<4.*n*n) return -1.;
        return (n*ab-a*b)/std::sqrt(da*db);
    }
};

// Five-point high-pass rejects a constant veil and linear illumination
// ramp. Both images use the same world-space stencil. Skip a stencil if
// ANY tap is covered by UI. Clipping bounds the influence of residual text
// and saturated edges. No map-wide filtering or heap allocation is needed.
inline double refine(const Query &q,const Plane &map,int px,int py,double (&score)[3][3],
                     bool recovery) {
    const auto &img=q.gray[0],&mask=q.weight[0];
    const int r=q.radius,d=std::max(2,r/12),step=std::max(1,(r+29)/30);
    Moment detail[3][3]{},sector[4]{};
    auto high=[&](const byte *p,int stride,int clip) {
        int v=4*p[0]-p[-d]-p[d]-p[-d*stride]-p[d*stride];
        return std::clamp(v,-clip,clip);
    };
    for(int y=d-r;y<=r-d;y+=step) for(int x=d-r;x<=r-d;x+=step) {
        auto m=mask.row(r+y)+r+x;
        if(!*m || !m[-d] || !m[d] || !m[-d*mask.w] || !m[d*mask.w]) continue;
        int a=high(img.row(r+y)+r+x,img.w,64);
        for(int j=-1;j<=1;++j) for(int i=-1;i<=1;++i) {
            int b=high(map.row(py+y+j)+px+x+i,map.w,192);
            detail[j+1][i+1].add(a,b);
            if(!i && !j) sector[(x>=0)+2*(y>=0)].add(a,b);
        }
    }
    int agree=0;
    for(auto &s:sector) agree+=s.ncc()>=(recovery?.50:.35);
    const double hp=detail[1][1].ncc();
    if(agree<3 || detail[1][1].n<192 || hp<(recovery?.75:.55)) return 0.;
    for(int j=0;j<3;++j) for(int i=0;i<3;++i)
        score[j][i]=.5*(score[j][i]+detail[j][i].ncc());
    return hp;
}

} // namespace gt::glare
