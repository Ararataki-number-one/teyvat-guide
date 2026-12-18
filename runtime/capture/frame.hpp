#pragma once
#include "world_frame.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace tg {
inline constexpr int big_side=256;

struct Rect {
    int x{},y{},w{},h{};
    bool operator==(const Rect &) const=default;
    bool fits(int width,int height) const {
        return w>=4 && h>=4 && w<=width && h<=height &&
               x>=0 && y>=0 && x<=width-w && y<=height-h;
    }
};
// Exact same pixel scale on both axes; the rounding error stays inside
// the 60%-wide center crop, and its actual origin is preserved.
inline Rect bigmap_crop(int width,int height) {
    const int size=std::min(width,height)*3/5;
    return { (width-size)/2,(height-size)/2,size,size };
}
struct Layout {
    Rect map,prompt,loot;
    bool operator==(const Layout &) const=default;
};
inline Layout hud_layout(int width,int height,const Layout &overrides={}) {
    if(width<320 || height<180 || width>16384 || height>16384)
        throw std::invalid_argument("invalid client dimensions");
    // The 16:10 client centers a width-scaled 16:9 HUD vertically. For
    // 16:9 and ultrawide keep the original height-scaled capture layout.
    const bool tall=height*16>width*9;
    const double k=tall?width/1920.:height/1080.;
    const double yoff=tall?(height-width*9./16.)/2.:0.;
    auto roi=[&](Rect set,double cx,double cy,int w,int h) {
        if(set.w || set.h) {
            if(!set.fits(width,height)) throw std::invalid_argument("ROI outside client");
            return set;
        }
        int sx=std::min(width,int(std::nearbyint(w*k))),sy=std::min(height,int(std::nearbyint(h*k)));
        return Rect{std::clamp(int(std::nearbyint(cx))-sx/2,0,width-sx),
                    std::clamp(int(std::nearbyint(cy))-sy/2,0,height-sy),sx,sy};
    };
    const auto map=roi(overrides.map,168*k,125*k+yoff,210,210);
    Layout layout{map,
                  roi(overrides.prompt,width/2.+310*k,height/2.+18*k,300,120),
                  roi(overrides.loot,205*k,height/2.,300,200)};
    if(layout.map.w!=layout.map.h || layout.map.w<32)
        throw std::invalid_argument("minimap must be square and at least 32 pixels");
    for(auto box:{layout.map,layout.prompt,layout.loot})
        if(box.w>2048 || box.h>2048) throw std::invalid_argument("ROI exceeds 2048px");
    return layout;
}
using Byte = std::uint8_t;
template<int W,int H> struct Buffer {
    static constexpr int width=W,height=H;
    std::array<Byte,4*W*H> bgra;
    const Byte *at(int x,int y) const {return bgra.data()+4*(y*W+x);}
    Byte *at(int x,int y) {return bgra.data()+4*(y*W+x);}
};
struct CaptureFrame {
    Buffer<240,240> map;
    Buffer<big_side,big_side> big;
    Rect big_crop;
    int client_width{},client_height{};
    Buffer<300,120> prompt;
    Buffer<300,200> loot;
    double time{},big_time{};
    std::uint64_t epoch{},gate{};
    int aux_target{-1};
    bool aux_fresh{},big_fresh{},cold_probe{}; // false means prompt & loot buffers must not be read
    void invalidate_aux() noexcept {aux_target=-1;aux_fresh=false;}
};
template<class T,std::size_t N> class Ring {
    static_assert(N>=2);
    std::array<T,N> slots_;
    alignas(64) std::atomic<std::uint64_t> written_{0};
    alignas(64) std::atomic<std::uint64_t> read_{0};
public:
    Ring()=default;
    Ring(const Ring &)=delete;
    // One producer, one consumer. No pointer survives commit/release.
    T *begin_write() {
        auto w=written_.load(std::memory_order_relaxed);
        return w-read_.load(std::memory_order_acquire)<N?&slots_[w%N]:nullptr;
    }
    void commit() { written_.fetch_add(1,std::memory_order_release); }
    std::uint64_t ready_count() const { // consumer only
        return written_.load(std::memory_order_acquire)-read_.load(std::memory_order_relaxed);
    }
    // Lookahead is consumer-only; committed slots remain immutable until release.
    const T *begin_read(std::uint64_t ahead=0) const {
        auto r=read_.load(std::memory_order_relaxed);
        return ahead<written_.load(std::memory_order_acquire)-r?&slots_[(r+ahead)%N]:nullptr;
    }
    void release() { read_.fetch_add(1,std::memory_order_release); }
};
inline float half_float(std::uint16_t bits) {
    int exponent=(bits>>10)&31,mantissa=bits&1023;
    if((bits&0x8000) || exponent==31) return 0.f;
    if(exponent==0) return std::ldexp(float(mantissa),-24);
    return std::ldexp(1.f+float(mantissa)/1024,exponent-15);
}
inline Byte hdr_to_sdr(std::uint16_t bits) {
    // Reinhard compression on non-negative linear scRGB and sRGB encoding.
    float x=half_float(bits);
    float l=x/(1+x);
    float s=l<=.0031308f ? 12.92f*l : 1.055f*std::pow(l,1/2.4f)-.055f;
    return Byte(std::clamp(int(s*255+.5f),0,255));
}
} // namespace tg
