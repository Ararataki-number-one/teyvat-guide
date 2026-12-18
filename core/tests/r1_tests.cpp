#include "synthetic.hpp"
#include "../tracker/ncc.hpp"
#include "tracker/view.hpp"
#include <array>
#include <cstdlib>
#include <new>
#include <iomanip>
#include <algorithm>

namespace {
std::size_t allocs=0;
bool counting=false;
}
void *operator new(std::size_t n) {
    if(counting) ++allocs;
    if(void *p=std::malloc(n?n:1)) return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n) {return ::operator new(n);}
void operator delete(void *p) noexcept {std::free(p);}
void operator delete[](void *p) noexcept {std::free(p);}
void operator delete(void *p,std::size_t) noexcept {std::free(p);}
void operator delete[](void *p,std::size_t) noexcept {std::free(p);}

using namespace synth;
namespace {
void simd_and_cache(const fs::path &path,const Plane &a) {
    gt::Kernel k{};
    std::array<byte,280> v{};
    k.size=256;
    for(int j=0;j<int(v.size());++j) v[j]=byte((j*j+3*j)%233);
    for(int i=0;i<k.size;++i) {
        float w=i%3?.5f:1.f;
        k.samples[i]={i,w,(i%2?-1.f:1.f)*w};
        k.sum_w+=w;k.variance+=w;
    }
    auto scalar=gt::scalar_ncc_step2(k,v.data()),fast=gt::fast_ncc_step2()(k,v.data());
    for(int i=0;i<8;++i) {
        auto ref=gt::scalar_ncc(k,v.data()+2*i);
        check(std::abs(scalar[i]-ref[0])<1e-6 && std::abs(fast[i]-ref[0])<1e-4,"true stride two");
    }
    Plane dense;gt::scharr(a,dense);
    for(int y=1;y<a.h-1;y+=11) for(int x=1;x<a.w-1;x+=7)
        check(dense.row(y)[x]==gt::scharr_at(a,x,y),"sparse Scharr agreement");
    gt::Map m(path);
    Plane patch;
    m.region(0,0,0,0,a.w,a.h,patch);
    auto first=m.health();
    m.region(0,0,0,0,a.w,a.h,patch);
    auto second=m.health();
    check(first.checked>9 && second.checked==first.checked && second.misses>first.misses &&
          !second.invalid && patch.data==a.data,"first-touch tile checksum caching after LRU eviction");
}

double delta(double a,double b) {return std::abs(std::remainder(a-b,360.));}
void overlay(Crop &crop,double yaw,double width,double opacity,int style,unsigned seed) {
    std::mt19937 rng(seed);
    for(int y=0;y<crop.size;++y) for(int x=0;x<crop.size;++x) {
        int u=x-crop.size/2,v=y-crop.size/2,d=u*u+v*v;
        if(d<19*19 || d>98*98) continue;
        auto p=crop.pixel(x,y);
        double angle=gt::degrees(std::atan2(double(u),double(-v))*180/std::numbers::pi);
        bool inside=delta(angle,yaw)<width*.5 || (style==2 && delta(angle,yaw+180)<width*.5);
        const int ink[3]{255,style?232:222,style?205:114};
        for(int i=0;i<3;++i) {
            int noise=style==1?int(rng()%9)-4:0;
            double blend=inside?opacity:0.;
            p[i]=byte(std::clamp(int(p[i]*(1-blend)+ink[i]*blend)+noise,0,255));
        }
        if(style==1 && u>20 && u<44 && v>-17 && v<10)
            {p[0]=40;p[1]=208;p[2]=255;}
    }
}
void unavailable(gt_tracker *t) {
    double yaw=111,confidence=111;
    check(gt_view_yaw(t,&yaw,&confidence)==0 && std::isnan(yaw) && confidence==0,
          "unavailable view does not leak a previous estimate");
}
void views(const fs::path &path,const Plane &a) {
    auto t=synth::open(path);Crop crop(240,4);
    double y{},confidence{};
    check(gt_view_yaw(nullptr,&y,&confidence)<0 && gt_view_yaw(t.get(),&y,nullptr)<0 &&
          gt_view_yaw(t.get(),&y,&y)<0,"invalid yaw output pointers");
    unavailable(t.get());
    std::array<double,72> errors{};
    int n=0;
    for(int k=0;k<3;++k) {
        double rot=k==2?33.:0.;
        check(gt_configure(t.get(),1,rot,0)==0 && gt_seed(t.get(),422,322,0,0)==0,"view seed");
        for(int i=0;i<24;++i) {
            double expected=i*15+1.25;
            crop.make(a,422,322,1,rot);
            overlay(crop,expected,55+15*(i%4),k==0?.24:.28,k==0?0:1,991+i);
            auto p=crop.track(t.get(),i*.125,GT_LOCAL_ONLY);
            check(p.status==GT_LOCAL && std::hypot(p.x-422,p.y-322)<.5,"sector pose");
            check(delta(p.heading,rot)<10,"heading independent of FOV");
            check(!gt_view_yaw(t.get(),&y,&confidence) && std::isfinite(y) &&
                  confidence>=.45 && confidence<=1,"missing high-confidence sector");
            errors[n++]=delta(y,expected+rot);
        }
    }
    std::sort(errors.begin(),errors.end());
    std::cout<<"view_yaw n="<<n<<" p95_deg="<<errors[68]<<" max_deg="<<errors.back()<<'\n';
    check(errors[68]<4 && errors.back()<7,"unreliable sector bearing");
    crop.make(a,422,322,1,33);
    crop.track(t.get(),3.1,GT_LOCAL_ONLY);unavailable(t.get());
    // A plausible map-color artifact: diffuse weak blue strip crossing several
    // rings. Low color contrast is not enough to return a view yaw.
    for(int v=-96;v<-12;++v) for(int u=-23;u<=22;++u) {
        auto p=crop.pixel(120+u,120+v);
        int b=std::min(255,int(p[2])+9);
        p[0]=byte(b);p[1]=byte(std::min(255,int(p[2])+3));
    }
    crop.track(t.get(),3.15,GT_LOCAL_ONLY);unavailable(t.get());
    crop.make(a,422,322,1,33);
    overlay(crop,30,64,.3,2,57);
    crop.track(t.get(),3.2,GT_LOCAL_ONLY);unavailable(t.get());
    Crop gray(240,1);gray.make(a,422,322,1,33);
    check(gray.track(t.get(),3.3,GT_LOCAL_ONLY).status==GT_LOCAL,"gray localization");
    unavailable(t.get());
    crop.make(a,422,322,1,33);overlay(crop,84,90,.32,0,13);
    crop.track(t.get(),3.4,GT_LOCAL_ONLY);
    check(!gt_view_yaw(t.get(),&y,&confidence) && std::isfinite(y),"sector restored");
    check(gt_reset(t.get())==0,"reset");unavailable(t.get());
    crop.track(t.get(),0,GT_LOCAL_ONLY);unavailable(t.get());
}

void hot_path(const fs::path &path,const Plane &a) {
    auto t=synth::open(path);Crop crop(240,4);
    check(gt_seed(t.get(),245,358,0,0)==0,"hot seed");
    double now=0,error=0;int misses=0;
    for(int i=0;i<128;++i) {
        double x=245+3.1*i,y=358+12*std::sin(.1*i);
        crop.make(a,x,y);now+=i%2?.125:.19;
        counting=true;
        auto pose=crop.track(t.get(),now,GT_LOCAL_ONLY);
        counting=false;
        misses+=pose.status!=GT_LOCAL;
        error=std::max(error,std::hypot(pose.x-x,pose.y-y));
    }
    std::cout<<"static core default 240x240 local n=128 operator_new="<<allocs
             <<" misses="<<misses<<" max_px="<<error<<'\n';
    check(allocs==0 && !misses && error<.5,"hot-loop new or position regression");
}
}
int main() try {
    static_assert(sizeof(gt_pose)==56 && offsetof(gt_pose,status)==52 && GT_ABI_VERSION==1);
    Scratch tmp;auto path=tmp.dir/"r1.gmap";
    auto a=terrain(920,680,18124);
    gt::build_map(path,1,2,[&](unsigned){return a;});
    simd_and_cache(path,a);views(path,a);hot_path(path,a);
    return 0;
} catch(const std::exception &e) {counting=false;std::cerr<<e.what()<<'\n';return 1;}
