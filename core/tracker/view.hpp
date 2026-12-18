#pragma once
#include "preprocess.hpp"

namespace gt {
struct ViewYaw {double degrees{NAN},confidence{};};

// The heading comes from the central player arrow. This estimator samples only
// the outer annulus; it never consumes heading, motion or a previous view.
class Cone {
    static constexpr int N=120,K=16;
    std::array<std::ptrdiff_t,N*K> offsets_{};
    int size_{},stride_{},channels_{};
    void prepare(int size,int stride,int channels) {
        if(size_==size && stride_==stride && channels_==channels) return;
        size_=size;stride_=stride;channels_=channels;
        for(int i=0;i<N;++i) {
            double a=radians(i*360./N),s=std::sin(a),c=std::cos(a);
            for(int j=0;j<K;++j) {
                double r=size*(.08+.33*j/(K-1));
                offsets_[K*i+j]=std::ptrdiff_t(std::lround(r*s))*channels-
                                std::ptrdiff_t(std::lround(r*c))*stride;
            }
        }
    }
public:
    ViewYaw measure(const Frame &f,double rotation);
};
} // namespace gt
