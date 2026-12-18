// Independent procedural truth. This does not load or alter the live frames.
#include "synthetic.hpp"
#include "tracker/glare.hpp"
#include <iomanip>

namespace {
using namespace synth;
void simulate(Crop &f,const Plane &a,int base,int light) {
    f.make(a,348,321,1.,0.,false);
    for(int y=-120;y<120;++y) for(int x=-120;x<120;++x) {
        auto p=f.pixel(120+x,120+y);
        const double ramp=light*(x+.5*y)/120;
        const int g=int(std::round(base+.48*(int(p[0])-120)+ramp));
        p[0]=byte(std::clamp(g+12,0,255));p[1]=byte(std::clamp(g+4,0,255));
        p[2]=byte(std::clamp(g-10,0,255));
        // Slightly off-center, triangular cyan pointer at (+3,-2).
        const int u=x-3,v=y+2;
        if(v>=-14 && v<=7 && std::abs(u)*7<=(v+14)*4) {
            p[0]=249;p[1]=224;p[2]=19;
        }
    }
}
gt::Frame frame(const Crop &c) { return {c.pixels.data(),240,240,c.stride,4}; }
void reject(const fs::path &path,const Crop &crop) {
    auto t=synth::open(path);
    // Crop::track has no const overload. Go through the real ABI.
    gt_pose p{};
    check(!gt_track(t.get(),crop.pixels.data(),240,240,crop.stride,GT_BGRA8,0,GT_GLOBAL_ONLY,&p),
          "negative call failed");
    check(p.status==GT_LOST && std::isnan(p.x) && std::isnan(p.y),"unverified recovery");
}
}
int main() try {
    using namespace synth;
    Scratch tmp;
    auto path=tmp.dir/"bright.gmap",wrong=tmp.dir/"wrong.gmap",dup=tmp.dir/"duplicate.gmap";
    const auto a=terrain(704,672,8364);
    gt::build_map(path,1,1.,[&](unsigned){return a;});
    gt::build_map(wrong,1,1.,[](unsigned){return terrain(704,672,8852);});
    gt::build_map(dup,2,1.,[&](unsigned){return a;});
    for(auto [base,light]:{std::pair{180,50},std::pair{208,70}}) {
        Crop crop(240,4);
        simulate(crop,a,base,light);
        gt::Query q;
        q.process(frame(crop),1.,0.,3);
        check(q.pale_player && (q.bright==(base>200)),"expected mixed and bright branches");
        auto move=gt::glare::player_shift(frame(crop),1.,90.);
        check(move && std::hypot(move.x-2.,move.y-3.)<.5,"pointer rotation");
        auto neutral=crop;
        for(int y=0;y<240;++y) for(int x=0;x<240;++x) {
            auto p=neutral.pixel(x,y);
            auto g=gt::luminance(p[2],p[1],p[0]);
            p[0]=p[1]=p[2]=g;
        }
        // The luma is bit-identical, but without the pointer the ordinary
        // search must abstain. This checks a recovery, not just refinement.
        gt::Query control;
        control.process(frame(neutral),1.,0.,3);
        check(q.gray[0].data==control.gray[0].data && q.weight[0].data==control.weight[0].data &&
              !control.pale_player,"negative control changed the texture");
        reject(path,neutral);
        reject(wrong,crop);reject(dup,crop);
        auto ambiguous=crop;
        for(int y=116;y<124;++y) for(int x=98;x<106;++x) {
            auto p=ambiguous.pixel(x,y);
            p[0]=249;p[1]=224;p[2]=19;
        }
        check(!gt::glare::player_shift(frame(ambiguous),1.,0.),"competing cyan region accepted");
        reject(path,ambiguous);
        auto t=synth::open(path);
        for(int i=0;i<3;++i) {
            auto p=crop.track(t.get(),i*.125,i?GT_LOCAL_ONLY:GT_GLOBAL_ONLY);
            double err=std::hypot(p.x-351,p.y-319);
            std::cout<<"synthetic base="<<base<<" status="<<p.status<<" error="<<err
                     <<" score="<<p.score<<'\n';
            check(p.status==(i?GT_LOCAL:GT_GLOBAL) && err<.60 && p.score<=.80,
                  "high-pass rescue or local handoff failed");
        }
    }
    return 0;
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
