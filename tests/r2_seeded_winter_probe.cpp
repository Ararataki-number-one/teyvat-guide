#include "../core/tests/synthetic.hpp"
#include "../core/tracker/ncc.hpp"
#include <iomanip>

using namespace synth;
namespace {
void unpack_test() {
#ifdef GT_HAS_AVX2
    if(gt::fast_ncc()!=gt::avx2_ncc) return;
    std::mt19937 rng(5014);
    std::array<byte,4*241> pixels;
    std::array<byte,241> luminance{},mask{};
    for(int i=0;i<128;++i) {
        for(auto &v:pixels) v=byte(rng());
        gt::avx2_unpack_bgra(pixels.data(),241,luminance.data(),mask.data());
        for(int x=0;x<241;++x) {
            auto p=pixels.data()+4*x;
            check(luminance[x]==gt::luminance(p[2],p[1],p[0]) &&
                  mask[x]==(gt::dynamic_icon(p[2],p[1],p[0])?0:255),"BGRA SIMD / scalar mismatch");
        }
    }
#endif
}
// Absolute truth is continuously varying map position. Alter only the sensor
// pixels, never the map. Snow is pale and low-contrast, with uneven light,
// additive noise, clipped white patches, HUD icons and a dark-edged white star.
void winter(Crop &crop,const Plane &map,double x,double y,int step) {
    crop.make(map,x,y);
    std::uint32_t seed=0xe55866a7+step;
    for(int v=0;v<240;++v) for(int u=0;u<240;++u) {
        auto p=crop.pixel(u,v);
        if(p[0]!=p[1] || p[1]!=p[2] || p[0]==0 || p[0]==255) continue;
        seed=seed*1664525u+1013904223u;
        int gradient=(u-120)/9+(v-120)/13;
        int z=201+(int(p[0])-116)/3+gradient+int(seed>>29)-3;
        p[0]=byte(std::clamp(z+8,0,255));p[1]=byte(std::clamp(z+2,0,255));
        p[2]=byte(std::clamp(z-7,0,255));
        int dx=u-74-step%9,dy=v-98;
        if(dx*dx+dy*dy<24*24) p[0]=p[1]=p[2]=255;
        dx=std::abs(u-165);dy=std::abs(v-157);
        if(std::max(dx,dy)<=7 && std::min(dx,dy)<=2)
            p[0]=p[1]=p[2]=std::min(dx,dy)?53:255;
    }
}
}
// Independent known-initial-pose comparison; the native winter target also tests cold L3.
int main(int argc,char **argv) try {
    int n=argc==2?std::stoi(argv[1]):160;
    if(n<10 || n>100000) throw std::invalid_argument("frame count outside 10..100000");
    unpack_test();
    Scratch tmp;
    auto path=tmp.dir/"winter.gmap";
    auto map=terrain(1536,1024,704013);
    gt::build_map(path,1,2,[&](unsigned){return map;});
    auto tracker=synth::open(path);
    Crop crop(240,4);
    auto now=[](){return std::chrono::steady_clock::now();};
    int missed=0,global_bad=0;
    std::vector<double> times,errors;
    for(int i=-10;i<n;++i) {
        double x=660.4+300*std::sin(i*.018),y=495.8+290*std::cos(i*.014);
        winter(crop,map,x,y,i+10);
        auto t=now();
        if(i==-10) check(gt_seed(tracker.get(),x,y,0,0.)==0,"initial known pose");
        auto pose=crop.track(tracker.get(),(i+11)*.125,GT_LOCAL_ONLY);
        auto elapsed=std::chrono::duration<double,std::milli>(now()-t).count();
        if(i<0) continue;
        times.push_back(elapsed);
        if(pose.status!=GT_LOCAL) ++missed;
        else errors.push_back(std::hypot(x-pose.x,y-pose.y));
    }
    for(int i=0;i<10;++i) {
        double x=258.5+90.4*i,y=170.2+46.8*i;
        winter(crop,map,x,y,i+5);
        auto p=crop.track(tracker.get(),(n+11+i)*.125,GT_GLOBAL_ONLY);
        global_bad+=p.status!=GT_GLOBAL || !(std::hypot(x-p.x,y-p.y)<.5);
    }
    std::fill(crop.pixels.begin(),crop.pixels.end(),250);
    check(crop.track(tracker.get(),(n+21)*.125,GT_AUTO).status==GT_LOST,"whiteout failure");
    std::sort(times.begin(),times.end());std::sort(errors.begin(),errors.end());
    auto pct=[](auto &v,double p){return v.empty()?NAN:v[std::size_t(std::ceil(v.size()*p))-1];};
    std::cout<<std::fixed<<std::setprecision(6)<<"winter known-seed synthetic 1536x1024 240-BGRA SIMD="<<gt::ncc_name()
        <<" n="<<n<<" L1_misses="<<missed<<" L3_bad_of_10="<<global_bad
        <<" p50_ms="<<pct(times,.50)<<" p95_ms="<<pct(times,.95)<<" p99_ms="<<pct(times,.99)
        <<" max_ms="<<times.back()<<" p95_px="<<pct(errors,.95)<<" max_px="<<pct(errors,1.)<<'\n';
    return missed || global_bad || errors.empty() || errors.back()>=.5?1:0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}

