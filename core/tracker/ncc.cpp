#include "ncc.hpp"
#if defined(_MSC_VER) && defined(GT_HAS_AVX2)
#include <intrin.h>
#endif
namespace gt {
template<int step> static Scores scalar(const Kernel &k,const byte *at) {
    Scores out{};
    for(int lane=0;lane<8;++lane) {
        double xy=0, x=0, xx=0;
        for(int i=0;i<k.size;++i) {
            auto &s=k.samples[i];
            double v=int(at[s.offset+lane*step])-128;
            xy+=v*s.centered; x+=v*s.weight; xx+=v*v*s.weight;
        }
        double var=xx-x*x/k.sum_w;
        out[lane]=var>1e-4 && k.variance>1e-4
            ? float(std::clamp(xy/std::sqrt(var*k.variance),-1.,1.)) : -1.f;
    }
    return out;
}
Scores scalar_ncc(const Kernel &k,const byte *at) {return scalar<1>(k,at);}
Scores scalar_ncc_step2(const Kernel &k,const byte *at) {return scalar<2>(k,at);}
NccFn fast_ncc_step2() {
#ifdef GT_HAS_AVX2
    if(fast_ncc()==avx2_ncc) return avx2_ncc_step2;
#endif
    return scalar_ncc_step2;
}
NccFn fast_ncc() {
#ifdef GT_HAS_AVX2
#ifdef _MSC_VER
    int info[4]{};
    __cpuid(info,0);
    if(info[0]<7) return scalar_ncc;
    __cpuidex(info,1,0);
    if((info[2]&0x18000000)!=0x18000000 || (_xgetbv(0)&6)!=6) return scalar_ncc;
    __cpuidex(info,7,0);
    if((info[1]&(1<<5))!=0) return avx2_ncc;
#else
    if(__builtin_cpu_supports("avx2")) return avx2_ncc;
#endif
#endif
    return scalar_ncc;
}
const char *ncc_name() { return fast_ncc()==scalar_ncc ? "scalar" : "avx2"; }
} // namespace gt
