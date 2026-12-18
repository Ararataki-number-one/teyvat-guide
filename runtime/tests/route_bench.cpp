#include "app/route_index.hpp"
#include "overlay/hud_model.hpp"
#include <iomanip>
#include <iostream>
#include <numeric>

using namespace tg;
using Clock=std::chrono::steady_clock;
namespace {
void run(int mode,int count) {
    std::vector<Waypoint> path(10000);
    std::vector<Point> items(512);
    for(int i=0;i<int(path.size());++i) {
        double x=5.*i,y=1000+45*std::sin(.04*i);
        if(mode==1) {x=25000+24*std::cos(.031*i);y=1000+25*std::sin(.047*i);}
        if(mode==2) {x=25000+(i%2?0:1000);y=1000+(i%2?1000:0);}
        path[i]={x,y,double(i),0,0};
    }
    for(int i=0;i<int(items.size());++i) static_cast<Waypoint&>(items[i])=path[i*19];
    auto start=Clock::now();
    RouteIndex index(path,items);
    double build=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    std::vector<double> samples(count);
    int visits=0,examined=0,edges=0,symbols=0,capped=0;
    double sum=0;
    for(int i=-40;i<count;++i) {
        double x=25000+(mode?10:18000)*std::sin(.002*i);
        gt_pose pose{x,1000+15*std::cos(.013*i),0,.95,1,0,0,GT_LOCAL};
        auto t=Clock::now();
        auto s=index.slice(i<0?0:i%512,pose,109.2);
        hud::Chevrons arrows;
        for(int k=0;k<s.edge_count;++k) {
            int id=s.edges[k];
            auto a=map_offset(pose,path[id-1],240),b=map_offset(pose,path[id],240);
            if(clip_circle(a,b,109.2)) {sum+=a.x+b.y;arrows.add(id,a,b,109.2);}
        }
        for(int k=0;k<arrows.count;++k) sum+=arrows.values[k].tip.x;
        auto stop=Clock::now();
        if(i<0) continue;
        samples[i]=std::chrono::duration<double,std::micro>(stop-t).count();
        visits=std::max(visits,s.visited);examined=std::max(examined,s.examined);
        edges=std::max(edges,s.edge_count);symbols=std::max(symbols,s.point_count);
        capped+=s.simplified;sum+=s.progress;
        if(s.visited>512 || s.examined>4096 || s.edge_count>128 || s.point_count>32)
            throw std::runtime_error("index or render budget exceeded");
        if(mode==0 && (!s.edge_count || s.simplified)) throw std::runtime_error("sparse route regression");
        if(mode==1 && (!s.simplified || s.point_count!=32 || s.edge_count!=128))
            throw std::runtime_error("dense cluster regression");
        if(mode==2 && (s.edge_count || !s.simplified)) throw std::runtime_error("adversarial AABBs regression");
    }
    std::sort(samples.begin(),samples.end());
    auto pct=[&](double p){return samples[std::size_t(std::ceil(p*count))-1];};
    const char *name=mode==0?"sparse":mode==1?"dense":"overlap_offscreen";
    std::cout<<"route_10k_"<<name<<" n="<<count<<" build_ms="<<build<<" p50_us="<<pct(.5)
             <<" p95_us="<<pct(.95)<<" p99_us="<<pct(.99)<<" max_us="<<samples.back()
             <<" max_nodes="<<visits<<" max_examined="<<examined<<" max_edges="<<edges
             <<" max_symbols="<<symbols<<" simplified="<<capped<<" sum="<<sum<<'\n';
}
}
int main(int argc,char **argv) try {
    int n=argc>1?std::stoi(argv[1]):3000;
    if(n<1 || n>100000) throw std::invalid_argument("count outside 1..100000");
    std::cout<<std::fixed<<std::setprecision(4)
             <<"CPU only: index query + path transform, clip and chevron geometry, no Direct2D/GPU.\n";
    for(int mode=0;mode<3;++mode) run(mode,n);
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
