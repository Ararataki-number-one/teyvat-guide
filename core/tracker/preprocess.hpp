#pragma once
#include "../map/gmap.hpp"
#include <array>
#include <numbers>

namespace gt {
struct Frame {
    const byte *data;
    int w, h, stride, channels;
    bool rgb{};
    int red(const byte *p) const {return p[rgb?0:2];}
    int blue(const byte *p) const {return p[rgb?2:0];}
    // Accept compressed outlines only inside the player aperture. Farther
    // away a stronger core is needed so blue terrain remains usable.
    bool cyan(const byte *p) const {
        return blue(p)>185 && p[1]>165 && red(p)<115 && blue(p)-red(p)>=75;
    }
    bool saturated_cyan(const byte *p) const {return red(p)<90 && p[1]>180 && blue(p)>200;}
    const byte *pixel(int x,int y) const { return data+std::ptrdiff_t(y)*stride+x*channels; }
};
inline double degrees(double a) { return std::fmod(std::fmod(a,360.)+360.,360.); }
inline double radians(double a) { return a*(std::numbers::pi/180.); }
inline bool dynamic_icon(int r,int g,int b) {
    // HSV saturation and hue wedges, evaluated without converting all pixels.
    int v=std::max({r,g,b}), delta=v-std::min({r,g,b});
    if(v<158 || 3*delta<v) return false;
    // Yellow/orange task icon, blue or turquoise co-op marker.
    return (r>=g-26 && g>135 && r-b>65 && g-b>35) ||
           (b>=g-12 && b-r>65 && g>75);
}
double cyan_heading(const Frame &f);
// Geometry only: the white-arrow histogram uses the same integer offsets
// irrespective of frame size. Precompute a small common square exactly;
// larger offsets still use the identical atan2 expression.
inline int heading_bin(int x,int y) {
    const auto bin=[](int u,int v) {
        return int(degrees(std::atan2(double(u),double(-v))*180/std::numbers::pi+5)/10)%36;
    };
    constexpr int radius=32,side=2*radius+1;
    if(std::abs(x)>radius || std::abs(y)>radius) return bin(x,y);
    static const auto table=[&] {
        std::array<byte,side*side> bins{};
        for(int j=0;j<side;++j) for(int i=0;i<side;++i)
            if(i!=radius || j!=radius) bins[j*side+i]=byte(bin(i-radius,j-radius));
        return bins;
    }();
    return table[(y+radius)*side+x+radius];
}
inline double arrow_heading(const Frame &f) {
    if(f.channels<3) return NAN;
    const auto cyan=cyan_heading(f);
    if(std::isfinite(cyan)) return cyan;
    int cx=f.w/2,cy=f.h/2,r=std::min(f.w,f.h)/12;
    std::array<double,36> rays{};
    int count=0;
    for(int y=-r;y<=r;++y) for(int x=-r;x<=r;++x) {
        int d=x*x+y*y;
        if(d<4 || d>r*r) continue;
        auto p=f.pixel(cx+x,cy+y);
        int lo=std::min({p[0],p[1],p[2]}), hi=std::max({p[0],p[1],p[2]});
        if(lo<201 || hi-lo>38) continue;
        int i=heading_bin(x,y);
        rays[i]+=d*double(d);
        ++count;
    }
    if(count<5 || count>r*r*1.4) return NAN;
    double best=0,total=0; int direction=0;
    for(int i=0;i<36;++i) {
        double score=rays[i]+.7*(rays[(i+35)%36]+rays[(i+1)%36]);
        total+=rays[i];
        if(score>best) { direction=i; best=score; }
    }
    if(best<total*.19) return NAN;
    double off=(rays[(direction+1)%36]-rays[(direction+35)%36])/(best+1);
    return degrees(10*direction + std::clamp(off,-.5,.5)*10);
}
// Shared by scalar frames and the exact scalar tail of each AVX2 row.
// dx,dy are relative to the *source* player center, including warped crops.
inline bool marker(const Frame &f,const byte *p,bool cyan_player,int dx,int dy,int aperture) {
    const int r=f.red(p),g=p[1],b=f.blue(p);
    if(!cyan_player) return dynamic_icon(r,g,b);
    const bool central=dx*dx+dy*dy<=aperture*aperture;
    return (central?f.cyan(p):f.saturated_cyan(p)) ||
           (dynamic_icon(r,g,b) && (b-r>132 || r-b>100));
}
#ifdef GT_HAS_AVX2
// Returns whether any pixel passes the first luminance gate of mask_glyphs.
bool avx2_unpack_bgra(const byte *src,int size,byte *gray,byte *mask,
                      bool cyan_player=false,int cx=0,int dy=0,int aperture=0);
#endif
struct Query {
    struct Cell {float mean{},gain{};};
    std::array<Cell,16> cells{};
    bool bright{}, cyan_player{}, pale_player{};
    int low_cut{},high_cut{},cell_size{};
    void exposure(bool retry);
    std::array<Plane,levels> gray,weight;
    Plane raw, mask, tmp, radial;
    int cached_radius{-1};
    int radius{};
    void process(const Frame &f, double scale, double angle, int max_level,bool retry=false);
};
} // namespace gt
