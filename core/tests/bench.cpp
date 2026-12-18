#include "synthetic.hpp"
#include "../tracker/ncc.hpp"
#include <iomanip>
#include <numeric>
#include <cstdlib>
using namespace synth;
using Clock=std::chrono::steady_clock;
namespace {
double ms(Clock::time_point a,Clock::time_point b) {
    return std::chrono::duration<double,std::milli>(b-a).count();
}
void report(const char *key,std::vector<double> &v) {
    if(v.empty()) { std::cout<<key<<" no samples\n"; return; }
    std::sort(v.begin(),v.end());
    auto pct=[&](double p){ return v[std::size_t(std::ceil(v.size()*p))-1]; };
    std::cout<<key<<" n="<<v.size()<<" mean="<<std::accumulate(v.begin(),v.end(),0.)/v.size()
             <<" p50="<<pct(.5)<<" p95="<<pct(.95)<<" p99="<<pct(.99)<<" max="<<v.back()<<'\n';
}
}
int main(int argc,char **argv) try {
    int n=argc>1?std::stoi(argv[1]):500;
    if(n<1 || n>100000) throw std::invalid_argument("count outside 1..100000");
    Scratch scratch;
    auto path=scratch.dir/"bench.gmap";
    auto a=terrain(1536,1024,5201);
    gt::build_map(path,1,2,[&](unsigned){return a;});
    Crop crop(240,4);
    auto start=Clock::now();
    auto t=synth::open(path);
    double open_ms=ms(start,Clock::now());
    std::vector<double> local,global,errors;
    unsigned misses=0;
    for(int i=-10;i<n;++i) {
        double x=700.27+380*std::sin(i*.014),y=500.13+250*std::cos(i*.019);
        crop.make(a,x,y);
        start=Clock::now();
        auto p=crop.track(t.get(),(i+10)*.125,i==-10?GT_GLOBAL_ONLY:GT_LOCAL_ONLY);
        auto end=Clock::now();
        if(i<0) continue;
        local.push_back(ms(start,end));
        if(p.status!=GT_LOCAL) ++misses;
        else errors.push_back(std::hypot(x-p.x,y-p.y));
    }
    unsigned global_misses=0;
    for(int i=0;i<20;++i) {
        double x=200.35+57*i,y=230.2+25*i;
        crop.make(a,x,y);
        start=Clock::now();
        auto p=crop.track(t.get(),(n+10+i)*.125,GT_GLOBAL_ONLY);
        global.push_back(ms(start,Clock::now()));
        if(p.status!=GT_GLOBAL || !(std::hypot(x-p.x,y-p.y)<.5)) ++global_misses;
    }
    std::cout<<std::fixed<<std::setprecision(5)
        <<"synthetic map=1536x1024 layers=1 ROI=240x240 BGRA8 dt=0.125 radius=14 warmup=10 SIMD="
        <<gt::ncc_name()<<" map_open_ms="<<open_ms<<" L1_misses="<<misses
        <<" L3_misses_or_error_ge_0.5px="<<global_misses<<'\n';
    report("local_processing_ms",local); report("global_processing_ms",global);
    report("local_position_error_px",errors);
    return misses || global_misses || errors.empty() || errors.back()>=.5 ? 1 : 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 2; }
