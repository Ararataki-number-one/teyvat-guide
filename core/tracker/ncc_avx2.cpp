#include "ncc.hpp"
#include "preprocess.hpp"
#include <immintrin.h>
namespace gt {
static Scores normalized(const Kernel &k,__m256 xy,__m256 x,__m256 xx) {
    auto var=_mm256_sub_ps(xx,_mm256_div_ps(_mm256_mul_ps(x,x),_mm256_set1_ps(k.sum_w)));
    auto valid=_mm256_cmp_ps(var,_mm256_set1_ps(1e-4f),_CMP_GT_OQ);
    auto den=_mm256_sqrt_ps(_mm256_max_ps(_mm256_mul_ps(var,_mm256_set1_ps(k.variance)),
                                          _mm256_set1_ps(1e-8f)));
    auto z=_mm256_div_ps(xy,den);
    z=_mm256_max_ps(_mm256_set1_ps(-1.f),_mm256_min_ps(z,_mm256_set1_ps(1.f)));
    Scores result{};
    _mm256_storeu_ps(result.data(),_mm256_blendv_ps(_mm256_set1_ps(-1.f),z,valid));
    return result;
}
template<int step> static Scores avx(const Kernel &k,const byte *at) {
    auto xy=_mm256_setzero_ps(), x=xy, xx=xy;
    const auto mid=_mm256_set1_ps(128.f);
    for(int i=0;i<k.size;++i) {
        auto &s=k.samples[i];
        auto ptr=reinterpret_cast<const __m128i *>(at+s.offset);
        __m128i v8;
        if constexpr(step==2) {
            constexpr int skip=-1;
            const auto even=_mm_setr_epi8(0,2,4,6,8,10,12,14,skip,skip,skip,skip,skip,skip,skip,skip);
            v8=_mm_shuffle_epi8(_mm_loadu_si128(ptr),even);
        } else v8=_mm_loadl_epi64(ptr);
        auto v=_mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(v8)),mid);
        auto vw=_mm256_mul_ps(v,_mm256_set1_ps(s.weight));
        x=_mm256_add_ps(x,vw);
        xx=_mm256_add_ps(xx,_mm256_mul_ps(vw,v));
        xy=_mm256_add_ps(xy,_mm256_mul_ps(v,_mm256_set1_ps(s.centered)));
    }
    return normalized(k,xy,x,xx);
}
// Same samples and arithmetic order as three independent step-one rows.
// Broadcast each coefficient just once; do not approximate or reassociate.
std::array<Scores,3> avx2_polish_rows(const Kernel &k,const byte *at,int stride) {
    struct Accum {__m256 xy,x,xx;};
    Accum rows[3]{};
    const auto mid=_mm256_set1_ps(128.f);
    for(int i=0;i<k.size;++i) {
        const auto &s=k.samples[i];
        auto weight=_mm256_set1_ps(s.weight),centered=_mm256_set1_ps(s.centered);
        for(int j=0;j<3;++j) {
            auto ptr=reinterpret_cast<const __m128i *>(at+s.offset+j*stride);
            auto pixels=_mm256_cvtepu8_epi32(_mm_loadl_epi64(ptr));
            auto v=_mm256_sub_ps(_mm256_cvtepi32_ps(pixels),mid);
            auto vw=_mm256_mul_ps(v,weight);
            rows[j].x=_mm256_add_ps(rows[j].x,vw);
            rows[j].xx=_mm256_add_ps(rows[j].xx,_mm256_mul_ps(vw,v));
            rows[j].xy=_mm256_add_ps(rows[j].xy,_mm256_mul_ps(v,centered));
        }
    }
    std::array<Scores,3> out;
    for(int j=0;j<3;++j) out[j]=normalized(k,rows[j].xy,rows[j].x,rows[j].xx);
    return out;
}
Scores avx2_ncc(const Kernel &k,const byte *at) {return avx<1>(k,at);}
Scores avx2_ncc_step2(const Kernel &k,const byte *at) {return avx<2>(k,at);}
// Exact integer BGRA -> luminance and icon veto, including the cyan
// palette. Kept in this TU so non-AVX hosts never execute AVX instructions.
// Deinterleave sixteen pixels into signed 16-bit channels. After adding
// 128, Y is at most 65408, so a logical 8-bit shift gives exact luminance.
template<bool cyan>
static bool unpack(const byte *src,int size,byte *gray,byte *mask,int cx,int dy,int aperture) {
    auto num=[](int q){return _mm256_set1_epi16(static_cast<short>(q));};
    auto add=[](__m256i a,__m256i b){return _mm256_add_epi16(a,b);};
    auto sub=[](__m256i a,__m256i b){return _mm256_sub_epi16(a,b);};
    auto both=[](__m256i a,__m256i b){return _mm256_and_si256(a,b);};
    auto either=[](__m256i a,__m256i b){return _mm256_or_si256(a,b);};
    auto gt=[](__m256i a,__m256i b){return _mm256_cmpgt_epi16(a,b);};
    auto mul=[](__m256i a,__m256i b){return _mm256_mullo_epi16(a,b);};
    const auto zero=_mm256_setzero_si256();
    const auto order=_mm256_broadcastsi128_si256(
        _mm_setr_epi8(0,4,8,12,1,5,9,13,2,6,10,14,3,7,11,15));
    const auto columns=_mm256_setr_epi16(0,1,2,3,8,9,10,11,4,5,6,7,12,13,14,15);
    // The integral radius of this source row inside the circular aperture.
    int span=-1;
    if constexpr(cyan) {
        const int rr=aperture*aperture-dy*dy;
        if(rr>=0) span=int(std::sqrt(double(rr)));
    }
    auto peak=zero;
    int i=0;
    for(;i+16<=size;i+=16) {
        const auto *row=src+4*i;
        auto a=_mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(row)),order);
        auto v=_mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(row+32)),order);
        // Channel lanes are [0..3,8..11,4..7,12..15] in each vector.
        auto bg=_mm256_unpacklo_epi32(a,v);
        auto b=_mm256_unpacklo_epi8(bg,zero);
        auto g=_mm256_unpackhi_epi8(bg,zero);
        auto r=_mm256_unpacklo_epi8(_mm256_unpackhi_epi32(a,v),zero);
        auto y=_mm256_srli_epi16(add(add(mul(r,num(77)),mul(g,num(150))),
                                     add(mul(b,num(29)),num(128))),8);
        peak=_mm256_max_epi16(peak,y);
        auto hi=_mm256_max_epi16(r,_mm256_max_epi16(b,g));
        auto lo=_mm256_min_epi16(r,_mm256_min_epi16(b,g));
        auto active=both(gt(hi,num(157)),gt(mul(sub(hi,lo),num(3)),sub(hi,num(1))));
        auto keep=num(255);
        // Weak and saturated cyan imply hi>=186, lo<=114, hence
        // 3*(hi-lo)>=hi. No marker of either palette survives !active.
        if(!_mm256_testz_si256(active,active)) {
            auto warm=both(both(gt(sub(r,g),num(-27)),gt(g,num(135))),
                           both(gt(sub(r,b),num(cyan?100:65)),gt(sub(g,b),num(35))));
            auto cool=both(gt(sub(b,g),num(-13)),both(gt(sub(b,r),num(cyan?132:65)),gt(g,num(75))));
            auto veto=both(active,either(warm,cool));
            if constexpr(cyan) {
                // Saturated cyan is also weak cyan. Apply weak cyan only
                // to lanes inside the aperture, not the whole row/block.
                auto strong=both(gt(num(90),r),both(gt(g,num(180)),gt(b,num(200))));
                veto=either(veto,strong);
                if(span>=0 && i<=cx+span && i+15>=cx-span) {
                    auto dx=_mm256_abs_epi16(add(columns,num(i-cx)));
                    auto central=gt(num(span+1),dx);
                    auto weak=both(both(gt(b,num(185)),gt(g,num(165))),
                                   both(gt(num(115),r),gt(sub(b,r),num(74))));
                    veto=either(veto,both(central,weak));
                }
            }
            keep=_mm256_andnot_si256(veto,keep);
        }
        auto packed=_mm256_permutevar8x32_epi32(_mm256_packus_epi16(y,keep),
                                                  _mm256_setr_epi32(0,4,1,5,2,6,3,7));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(gray+i),_mm256_castsi256_si128(packed));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(mask+i),_mm256_extracti128_si256(packed,1));
    }
    bool candidate=_mm256_movemask_epi8(gt(peak,num(223)))!=0;
    const Frame bgra{src,size,1,size*4,4};
    for(;i<size;++i) {
        auto p=src+4*i;
        gray[i]=luminance(p[2],p[1],p[0]);
        candidate|=gray[i]>=224;
        mask[i]=marker(bgra,p,cyan,i-cx,dy,aperture)?0:255;
    }
    return candidate;
}
bool avx2_unpack_bgra(const byte *src,int size,byte *gray,byte *mask,bool cyan_player,
                      int cx,int dy,int aperture) {
    return cyan_player?unpack<true>(src,size,gray,mask,cx,dy,aperture):
                       unpack<false>(src,size,gray,mask,cx,dy,aperture);
}
} // namespace gt
