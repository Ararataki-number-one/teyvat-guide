#include "preprocess.hpp"
#include "view.hpp"
#include "ncc.hpp"
namespace gt {
// A cyan triangular head has three corners. Its third central moment finds
// the axes modulo 120 degrees; the bright rear hub resolves the direction.
// Thin arrows (no hub) instead use the weighted tip, as with a white arrow.
// All coordinates below are frame-relative, never atlas coordinates.
double cyan_heading(const Frame &f) {
    if(f.channels<3) return NAN;
    const int cx=f.w/2,cy=f.h/2,r=std::min(f.w,f.h)/8;
    // The original predicate requires two anchor pixels. Check that
    // necessary condition in the small hub first; do not infer absence
    // from the stricter 9-of-25 palette selector used by Query::process.
    int n=0,anchor=0;
    const int hub2=std::max(4,r*r/16),hub=int(std::sqrt(double(hub2)));
    for(int y=-hub;y<=hub && anchor<2;++y) for(int x=-hub;x<=hub;++x)
        if(x*x+y*y<=hub2 && f.cyan(f.pixel(cx+x,cy+y))) ++anchor;
    if(anchor<2) return NAN;
    double sx=0,sy=0;
    auto each=[&](auto visit) {
        for(int y=-r;y<=r;++y) for(int x=-r;x<=r;++x) {
            int d=x*x+y*y;
            if(d>r*r) continue;
            auto p=f.pixel(cx+x,cy+y);
            if(f.cyan(p)) visit(-double(y),double(x),d,p[1]);
        }
    };
    each([&](double x,double y,int,int) {
        ++n;sx+=x;sy+=y;
    });
    if(n<5 || n>1.7*r*r || std::hypot(sx,sy)>n*r*.52) return NAN;
    double u=0,v=0,mass=0,bx=0,by=0,bright=0,dx=0,dy=0,weight=0;
    each([&](double x,double y,int d,int g) {
        auto a=x-sx/n,b=y-sy/n,s=a*a+b*b;
        u+=a*(a*a-3*b*b);v+=b*(3*a*a-b*b);
        mass+=s*std::sqrt(s);
        double w=std::max(g-220,0);
        bx-=w*a;by-=w*b;bright+=w;
        double l=double(d)*d;
        dx+=l*x;dy+=l*y;weight+=l*std::sqrt(double(d));
    });
    auto bearing=[](double y,double x){return degrees(std::atan2(y,x)*180/std::numbers::pi);};
    if(mass>0 && std::hypot(u,v)>mass*.32 && bright>=2*n && std::hypot(bx,by)>.065*r*bright) {
        double axis=bearing(v,u)/3,ref=bearing(by,bx);
        double angle=axis+120*std::round((ref-axis)/120);
        if(std::abs(ref-angle)<38) return degrees(angle);
    }
    if(std::hypot(dx,dy)>.48*weight) return bearing(dy,dx);
    return NAN;
}
namespace {
// Near-white UI glyphs are tiny and contrast against multiple dark flanks.
// Uniform snow, broad pale terrain, and bright edges with a single flank
// are not white icons. Expand the mask to include outlines and hollow centers.
void mask_glyphs(const Frame &f,const Plane &luma,Plane &mask,int ox,int oy,
                 const byte *candidate) {
    const int radius=std::clamp(std::min(f.w,f.h)/17,4,18),pad=(radius+1)/2;
    for(int y=radius;y<luma.h-radius;y+=2) {
        if(!candidate[y]) continue;
        for(int x=radius;x<luma.w-radius;x+=2) {
            if(luma.row(y)[x]<224) continue;
            auto p=f.pixel(x+ox,y+oy);
            int lo=std::min({p[0],p[1],p[2]}),hi=std::max({p[0],p[1],p[2]});
            if(lo<214 || hi-lo>30) continue;
            int flanks=0;
            for(int j:{-radius,0,radius}) for(int i:{-radius,0,radius})
                flanks+=luma.row(y+j)[x+i]<162;
            if(flanks<3) continue;
            for(int j=y-pad;j<=y+pad;++j)
                std::fill_n(mask.row(j)+x-pad,2*pad+1,0);
        }
    }
}

// Extract and classify once, including on the non-unit-scale path. Only
// rows containing a pixel with Y >= 224 can hold a near-white glyph center.
// Neighbours and flanks still see every source row and the exact R5 mask.
void unpack_frame(const Frame &f,Plane &luma,Plane &mask,int ox,int oy,bool cyan_player) {
    const int width=luma.w,cx=f.w/2-ox,cy=f.h/2-oy,aperture=std::min(f.w,f.h)/8;
    if(f.channels==1) {
        for(int y=0;y<luma.h;++y) {
            std::copy_n(f.pixel(ox,y+oy),width,luma.row(y));
            std::fill_n(mask.row(y),width,255);
        }
        return;
    }
    // Use a once-per-query scratch array, not one allocation per frame.
    // Tracker::track validates both source dimensions before dispatch.
    std::array<byte,2048> candidate;
    if(luma.h>int(candidate.size())) throw std::invalid_argument("frame height exceeds 2048");
    auto scalar=[&]<int channels,bool cyan>() {
        for(int y=0;y<luma.h;++y) {
            auto p=f.pixel(ox,y+oy);
            auto g=luma.row(y),m=mask.row(y);
            int peak=0;
            for(int x=0;x<width;++x,p+=channels) {
                g[x]=luminance(f.red(p),p[1],f.blue(p));
                peak=std::max(peak,int(g[x]));
                m[x]=marker(f,p,cyan,x-cx,y-cy,aperture)?0:255;
            }
            candidate[y]=peak>=224;
        }
    };
#ifdef GT_HAS_AVX2
    if(f.channels==4 && !f.rgb && fast_ncc()==avx2_ncc) {
        for(int y=0;y<luma.h;++y)
            candidate[y]=avx2_unpack_bgra(f.pixel(ox,y+oy),width,luma.row(y),mask.row(y),
                                         cyan_player,cx,y-cy,aperture);
    } else
#endif
    if(f.channels==3) {
        if(cyan_player) scalar.template operator()<3,true>();
        else scalar.template operator()<3,false>();
    } else {
        if(cyan_player) scalar.template operator()<4,true>();
        else scalar.template operator()<4,false>();
    }
    mask_glyphs(f,luma,mask,ox,oy,candidate.data());
}
}

// A sparse, robust photometric field for snow/overexposure. The ordinary
// branch leaves every query sample exactly unchanged. Snow processing is
// independent of the tracker seed, current map and expected coordinates.
void Query::exposure(bool retry) {
    bright=false;
    pale_player=false;
    auto &g=gray[0],&m=weight[0];
    int step=std::max(1,g.w/28);
    std::array<int,256> counts{};
    int pale=0,total=0;
    for(int y=step/2;y<g.h;y+=step) for(int x=step/2;x<g.w;x+=step) {
        if(!m.row(y)[x]) continue;
        int v=g.row(y)[x];
        ++counts[v];pale+=v>=182;++total;
    }
    if(total<32 || 5*pale<2*total) return;
    auto q=[&](int pct) {
        int n=0;
        for(int i=0;i<256;++i) if((n+=counts[i])*100>=total*pct) return i;
        return 255;
    };
    // Mixed snow/sky may be below the 60% white-field gate. Permit a
    // separate, post-lock structural check for a pale low-contrast player
    // crop. The first pass keeps the original normalization and search.
    // An explicit retry may normalize that crop when raw matching failed.
    if(cyan_player && q(50)>=162 && q(75)-q(25)<=72) pale_player=true;
    if(5*pale<3*total && !(retry && pale_player)) return;
    bright=true;
    int median=q(50),span=std::max(6,q(75)-q(25));
    low_cut=std::max(0,median-3*span);
    high_cut=std::min(253,median+3*span);
    // Compute moments on a 4 x 4 grid, rejecting clipped pixels, dark HUD
    // outlines and task markers. Shrink toward a common luminance/contrast
    // when a cell has weak support. Local gains are intentionally bounded.
    cell_size=(g.w+3)/4;
    struct Moments {int n=0,sum=0,squares=0;};
    std::array<Moments,16> sums{};
    for(int y=step/2;y<g.h;y+=step) for(int x=step/2;x<g.w;x+=step) {
        int v=g.row(y)[x];
        if(!m.row(y)[x] || v<low_cut || v>high_cut) continue;
        auto &a=sums[4*(y/cell_size)+x/cell_size];
        ++a.n;a.sum+=v;a.squares+=v*v;
    }
    float scale=std::max(3.f,span*.74f);
    for(int i=0;i<16;++i) {
        auto &a=sums[i];
        float n=float(a.n+5),mean=(a.sum+5*median)/n;
        float var=(a.squares+5*(median*median+scale*scale))/n-mean*mean;
        float gain=std::clamp(scale/std::sqrt(std::max(4.f,var)),.65f,1.65f);
        cells[i]={mean,.25f+.75f*gain};
    }
}
void Query::process(const Frame &f,double scale,double angle,int max_level,bool retry) {
    cyan_player=false;
    if(f.channels>=3 && f.cyan(f.pixel(f.w/2,f.h/2))) {
        int hits=0;
        for(int y=-2;y<=2;++y) for(int x=-2;x<=2;++x)
            hits+=f.cyan(f.pixel(f.w/2+x,f.h/2+y));
        cyan_player=hits>=9;
    }
    int r=int(.46*std::min(f.w,f.h)*scale);
    if(r<12 || r>512) throw std::invalid_argument("scaled minimap radius outside 12..512");
    radius=(r+7)&~7;
    int size=2*radius+1;
    gray[0].init(size,size); weight[0].init(size,size);
    if(angle==0 && scale==1 && radius<f.w/2 && radius<f.h/2) {
        // Fast north-up path. Cache radial weights; color classification and
        // luminance extraction stay on the source rows without a warp pass.
        if(cached_radius!=r) {
            radial.init(size,size); cached_radius=r;
            for(int y=-radius;y<=radius;++y) for(int x=-radius;x<=radius;++x) {
                int d=x*x+y*y;
                radial.row(y+radius)[x+radius]=d<r*r/38 || d>(r-2)*(r-2) ? 0 :
                    byte(255-96*d/(r*r));
            }
        }
        mask.init(size,size);
        unpack_frame(f,gray[0],mask,f.w/2-radius,f.h/2-radius,cyan_player);
        for(int y=1;y<size-1;++y) {
            auto m=mask.row(y),w=weight[0].row(y),base=radial.row(y);
            for(int x=1;x<size-1;++x)
                w[x]=base[x]&m[x]&m[x-1]&m[x+1]&m[x-size]&m[x+size];
            w[0]=w[size-1]=0;
        }
        std::fill_n(weight[0].row(0),size,0);
        std::fill_n(weight[0].row(size-1),size,0);
    } else {
    raw.init(f.w,f.h); mask.init(f.w,f.h);
    unpack_frame(f,raw,mask,0,0,cyan_player);
    double c=std::cos(radians(angle))/scale,s=std::sin(radians(angle))/scale;
    bool direct=angle==0 && scale==1;
    for(int y=-radius;y<=radius;++y) {
        auto g=gray[0].row(y+radius),w=weight[0].row(y+radius);
        int limit=int(std::sqrt(double(std::max(0,r*r-y*y))));
        std::fill(g,g+size,0); std::fill(w,w+size,0);
        if(std::abs(y)>r) continue;
        for(int x=-limit;x<=limit;++x) {
            double u=f.w/2+c*x+s*y,v=f.h/2-s*x+c*y;
            int ix=int(u+.5),iy=int(v+.5);
            g[x+radius]=direct?raw.row(iy)[ix]:raw.bilinear(u,v);
            int d=x*x+y*y;
            if(d<r*r/38 || d>(r-2)*(r-2)) continue;
            if(!mask.row(iy)[ix] || !mask.get(ix-1,iy) || !mask.get(ix+1,iy) ||
               !mask.get(ix,iy-1) || !mask.get(ix,iy+1)) continue;
            w[x+radius]=byte(255-96*d/(r*r));
        }
    }
    }
    exposure(retry);
    // Normalize BEFORE decimation: otherwise a clipped patch, icon or
    // black circular border bleeds into valid coarse-pyramid neighbours.
    if(bright && max_level>0) {
        raw.init(size,size);
        for(int y=0;y<size;++y) for(int x=0;x<size;++x) {
            int v=gray[0].row(y)[x];auto &weight_here=weight[0].row(y)[x];
            auto c=cells[4*(y/cell_size)+x/cell_size];
            if(v<low_cut || v>high_cut) weight_here=0;
            raw.row(y)[x]=weight_here?byte(std::clamp(int(128.5f+3.f*(v-c.mean)*c.gain),0,255)):128;
        }
    }
    for(int i=1;i<=max_level;++i) {
        half(i==1 && bright?raw:gray[i-1],gray[i],tmp);
        half(weight[i-1],weight[i],tmp);
    }
}
ViewYaw Cone::measure(const Frame &f,double rotation) {
    if(f.channels<3 || std::min(f.w,f.h)<48) return {};
    prepare(std::min(f.w,f.h),f.stride,f.channels);
    auto base=f.pixel(f.w/2,f.h/2);
    std::array<int,N+1> sum{};
    std::array<std::array<int,4>,N> radial{},strong{};
    double energy=0;
    for(int i=0;i<N;++i) {
        int ray=0,occluded=0;
        for(int j=0;j<K;++j) {
            auto p=base+offsets_[K*i+j];
            int b=f.blue(p),g=p[1],r=f.red(p);
            // Weakly tinted blue-white and cyan are both useful. Suppress
            // white stars, gray terrain and opaque saturated map icons.
            if((r-b>65 && r>=g-26 && g>135) || (b-r>170 && b>=g-12 && g>75)) {
                ++occluded;continue;
            }
            if(b-r<4 || g-r< -5 || b-g< -12 || b<55 || r<15 || b-r>170) continue;
            int strength=std::min(64,2*(b-r)+(g-r));
            radial[i][j/4]+=strength;
            strong[i][j/4]+=b-r>=13;
            ray+=strength;
        }
        // Estimate evidence per unoccluded sample, with a twofold gain cap.
        if(occluded) ray=ray*K/std::max(K/2,K-occluded);
        sum[i+1]=sum[i]+ray;
        energy+=ray*ray;
    }
    const double total=sum[N],var=N*energy-total*total;
    if(total<500 || var<1) return {};
    // Circular two-mean sector fit: maximize between-group variance.
    // Prefix sums keep each width and bearing comparison constant time.
    double best=0;int start=0,width=0;
    for(int n=11;n<=49;++n) {
        double scale=1./(n*(N-n));
        for(int i=0;i<N;++i) {
            int end=i+n;
            int inside=(end<=N?sum[end]:sum[N]+sum[end-N])-sum[i];
            double net=inside*N-total*n;
            if(net<=0) continue;
            double score=net*net*scale;
            if(score>best) {best=score;start=i;width=n;}
        }
    }
    double fit=best/var;
    if(width==0 || fit<.50) return {};
    std::array<int,4> inside{},outside{},color_in{},color_out{};
    for(int j=0;j<N;++j) {
        auto &s=j<width?inside:outside;
        auto &c=j<width?color_in:color_out;
        int at=(start+j)%N;
        for(int k=0;k<4;++k) {s[k]+=radial[at][k];c[k]+=strong[at][k];}
    }
    int supported=0,corroborated=0;
    double contrast=0,background=0;
    for(int k=0;k<4;++k) {
        double other=outside[k]/double(N-width);
        double delta=inside[k]/double(width)-other;
        supported+=delta>=12;contrast+=delta;background+=other;
        // Tiny positive chroma differences can come from a colored map or
        // 4:2:0 decoder ringing. Require a distributed stronger tint as well
        // as the lower-threshold shape fit. Near-neutral cones may abstain.
        double share=color_in[k]/(4.*width),outside_share=color_out[k]/(4.*(N-width));
        corroborated+=share>=.18 && share-outside_share>=.14;
    }
    // A narrow stripe of blue UI pixels or a high-contrast lone marker
    // cannot define a camera bearing. Avoid a confident but stale fallback.
    if(supported<2 || corroborated<2 || contrast<50) return {};
    double mass=0,offset=0;
    for(int j=-2;j<width+2;++j) {
        int i=(start+j+N)%N;
        double w=std::clamp(sum[i+1]-sum[i]-background,0.,.65*contrast);
        mass+=w;offset+=j*w;
    }
    if(mass<=0) return {};
    double center=.5*(width-1);
    double sub=std::clamp(offset/mass-center,-1.,1.);
    double confidence=std::min(1.,std::sqrt(fit)*std::min(1.,contrast/140.));
    return {degrees(rotation+(start+center+sub)*360./N),confidence};
}
} // namespace gt
