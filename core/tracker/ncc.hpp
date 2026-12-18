#pragma once
#include "../map/image.hpp"
#include <array>
#include <span>

namespace gt {
// Template values are centered in double precision. Accumulate map values
// relative to 128 to limit cancellation on nearly uniform surfaces.
struct Sample { int offset; float weight, centered; };
struct Kernel {
    std::array<Sample,4096> samples;
    int size{};
    float sum_w{}, variance{};
};
using Scores = std::array<float,8>;
using NccFn = Scores (*)(const Kernel &, const byte *);
Scores scalar_ncc(const Kernel &, const byte *);
NccFn fast_ncc();
NccFn fast_ncc_step2();
Scores scalar_ncc_step2(const Kernel &,const byte *);
const char *ncc_name();
#ifdef GT_HAS_AVX2
Scores avx2_ncc_step2(const Kernel &,const byte *);
Scores avx2_ncc(const Kernel &, const byte *);
std::array<Scores,3> avx2_polish_rows(const Kernel &,const byte *at,int stride);
#endif
} // namespace gt
