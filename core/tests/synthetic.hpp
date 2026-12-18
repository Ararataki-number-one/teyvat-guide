#pragma once
#include "../api/gtrack_c_api.h"
#include "../map/gmap.hpp"
#include "../tracker/preprocess.hpp"
#include <chrono>
#include <iostream>
#include <random>
#include <string>
#include <vector>
namespace synth {
using gt::byte;
using gt::Plane;
namespace fs=std::filesystem;
inline void check(bool ok,const char *what) {
    if(!ok) throw std::runtime_error(std::string(what)+": "+gt_last_error());
}
struct Scratch {
    fs::path dir=fs::temp_directory_path()/("gtrack-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { if(!fs::create_directory(dir)) throw std::runtime_error("test directory unavailable"); }
    ~Scratch() { std::error_code ec; fs::remove_all(dir,ec); }
};
inline std::string utf8(const fs::path &p) {
    auto u=p.u8string();
    return {reinterpret_cast<const char *>(u.data()),u.size()};
}
using Handle=std::unique_ptr<gt_tracker,decltype(&gt_close)>;
inline Handle open(const fs::path &p) {
    Handle t(gt_open(utf8(p).c_str()),gt_close);
    check(bool(t),"gt_open"); return t;
}
// Three noise octaves and curved contours: reproducible, no game assets.
inline Plane terrain(int w,int h,unsigned seed) {
    std::mt19937 rng(seed);
    auto noise=[&](int k) {
        Plane p; p.init(w/k+2,h/k+2);
        for(auto &v:p.data) v=byte(rng()&255);
        return p;
    };
    auto a=noise(13),b=noise(5),c=noise(2);
    Plane t; t.init(w,h);
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
        int value=int(.46*a.bilinear(x/13.,y/13.)+.29*b.bilinear(x/5.,y/5.)+
                      .18*c.bilinear(x/2.,y/2.)+7);
        if((value%44)<3) value+=9;
        t.row(y)[x]=byte(value);
    }
    return t;
}
struct Crop {
    int size,stride,channels;
    std::vector<byte> pixels;
    explicit Crop(int n=160,int channels_=3):size(n),stride(n*channels_+5),
        channels(channels_),pixels(std::size_t(stride)*n) {}
    byte *pixel(int x,int y) { return pixels.data()+y*stride+x*channels; }
    void make(const Plane &map,double cx,double cy,double scale=1,double angle=0,
              bool icons=true) {
        double co=scale*std::cos(gt::radians(angle)),si=scale*std::sin(gt::radians(angle));
        int r=size/2;
        for(int y=0;y<size;++y) for(int x=0;x<size;++x) {
            int u=x-r,v=y-r;
            auto p=pixel(x,y);
            auto gray=map.bilinear(cx+co*u-si*v,cy+si*u+co*v);
            gray=byte(17+.84*gray);
            if(u*u+v*v>r*r) gray=0;
            std::fill(p,p+channels,gray);
            if(icons && channels>=3) {
                if(u>r/3 && u<r/2 && v>0 && v<r/4) {p[0]=0; p[1]=205; p[2]=255;}
                if(u<0 && u>-r/6 && v>r/3 && v<r/2) {p[0]=255;p[1]=175;p[2]=0;}
                if(v<=2 && v>=-r/8 && std::abs(u)<=(v+r/8)/3)
                    p[0]=p[1]=p[2]=255;
            }
            if(channels==4) p[3]=255;
        }
    }
    gt_pose track(gt_tracker *t,double now,int mode=GT_AUTO) const {
        gt_pose p{};
        check(gt_track(t,pixels.data(),size,size,stride,channels,now,mode,&p)==0,"gt_track");
        return p;
    }
};
} // namespace synth
