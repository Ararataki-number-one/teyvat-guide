// Linux verification helper, deliberately separate from the timed benchmark.
// Write binary records to stdout. See docs/R6-NATIVE.md for replay commands.
#include "synthetic.hpp"
#include <cstdio>
using namespace synth;
int main() {
    Scratch scratch;
    auto path=scratch.dir/"bench.gmap";
    auto a=terrain(1536,1024,5201);
    gt::build_map(path,1,2,[&](unsigned){return a;});
    Crop crop(240,4);
    auto t=synth::open(path);
    for(int i=-10;i<3000;++i) {
        double x=700.27+380*std::sin(i*.014),y=500.13+250*std::cos(i*.019);
        crop.make(a,x,y);
        auto p=crop.track(t.get(),(i+10)*.125,i==-10?GT_GLOBAL_ONLY:GT_LOCAL_ONLY);
        double yaw,conf;
        check(!gt_view_yaw(t.get(),&yaw,&conf),"gt_view_yaw");
        if(i<0)continue;
        check(p.status==GT_LOCAL,"local fix");
        std::fwrite(&p,sizeof p,1,stdout);
        std::fwrite(&yaw,sizeof yaw,1,stdout);
        std::fwrite(&conf,sizeof conf,1,stdout);
    }
}
