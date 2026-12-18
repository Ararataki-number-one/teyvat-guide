#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace gt {
using byte = std::uint8_t;

struct Plane {
    int w{}, h{};
    std::vector<byte> data;
    void init(int width, int height) {
        if (width <= 0 || height <= 0 || width > 65535 || height > 65535 ||
            std::uint64_t(width) * height > 268435456)
            throw std::invalid_argument("image dimensions out of bounds");
        w = width;
        h = height;
        data.resize(std::size_t(w) * h);
    }
    byte *row(int y) { return data.data() + std::size_t(y) * w; }
    const byte *row(int y) const { return data.data() + std::size_t(y) * w; }
    byte get(int x, int y) const {
        return row(std::clamp(y, 0, h - 1))[std::clamp(x, 0, w - 1)];
    }
    byte bilinear(double x, double y) const {
        int i = int(std::floor(x)), j = int(std::floor(y));
        double u = x - i, v = y - j;
        return byte((1 - v) * ((1 - u) * get(i, j) + u * get(i + 1, j)) +
                    v * ((1 - u) * get(i, j + 1) + u * get(i + 1, j + 1)) + .5);
    }
};

inline byte luminance(int red, int green, int blue) {
    return byte((77 * red + 150 * green + 29 * blue + 128) >> 8);
}

// Same Scharr operator as below, for sparse interior query samples.
inline byte scharr_at(const Plane &a,int x,int y) {
    auto m=a.row(y)+x,t=m-a.w,b=m+a.w;
    int dx=3*(t[1]-t[-1]+b[1]-b[-1])+10*(m[1]-m[-1]);
    int dy=3*(b[1]-t[1]+b[-1]-t[-1])+10*(*b-*t);
    return byte(std::min(255,(std::abs(dx)+std::abs(dy)+8)/16));
}
inline void scharr(const Plane &a, Plane &g) {
    g.init(a.w, a.h);
    for (int y = 0; y < a.h; ++y) {
        auto t = a.row(std::max(0, y - 1));
        auto m = a.row(y);
        auto b = a.row(std::min(a.h - 1, y + 1));
        auto out = g.row(y);
        auto one=[&](int x,int i,int j) {
            int dx = 3 * (t[j] - t[i] + b[j] - b[i]) + 10 * (m[j] - m[i]);
            int dy = 3 * (b[j] - t[j] + b[i] - t[i]) + 10 * (b[x] - t[x]);
            out[x] = byte(std::min(255, (std::abs(dx) + std::abs(dy) + 8) / 16));
        };
        one(0,0,std::min(1,a.w-1));
        for (int x=1;x<a.w-1;++x) one(x,x-1,x+1);
        if(a.w>1) one(a.w-1,a.w-2,a.w-1);
    }
}

// A symmetric five-tap filter keeps sample k exactly at coordinate 2k.
inline void half(const Plane &a, Plane &out, Plane &scratch) {
    int w = (a.w + 1) / 2;
    scratch.init(w, a.h);
    out.init(w, (a.h + 1) / 2);
    for (int y = 0; y < a.h; ++y) {
        auto row = a.row(y);
        auto dst = scratch.row(y);
        for (int x = 0; x < w; ++x) {
            int k = 2*x;
            dst[x] = byte((row[std::max(0,k-2)] + 4*row[std::max(0,k-1)] +
                6*row[k] + 4*row[std::min(a.w-1,k+1)] + row[std::min(a.w-1,k+2)] + 8) / 16);
        }
    }
    for (int y=0; y<out.h; ++y) {
        const byte *rows[5];
        for (int i=0;i<5;++i) rows[i] = scratch.row(std::clamp(2*y+i-2,0,a.h-1));
        for (int x=0; x<w; ++x)
            out.row(y)[x] = byte((rows[0][x]+4*rows[1][x]+6*rows[2][x]+4*rows[3][x]+rows[4][x]+8) / 16);
    }
}
} // namespace gt
