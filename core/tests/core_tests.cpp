#include "synthetic.hpp"
#include "../tracker/features.hpp"
#include "../tracker/ncc.hpp"
#include <cstring>
#include <fstream>
#include <thread>
using namespace synth;

static void coordinate(const gt_pose &p,double x,double y,int z,int mode,double tol=.5) {
    if(p.status!=mode || p.layer!=z || !(std::hypot(x-p.x,y-p.y)<tol)) {
        std::cerr << "wanted ("<<x<<','<<y<<") layer "<<z<<" status "<<mode
          <<" got ("<<p.x<<','<<p.y<<") layer "<<p.layer<<" status "<<p.status
          <<" score "<<p.score<<" angle "<<p.rotation<<'\n';
        throw std::runtime_error("incorrect pose");
    }
}
static void corrupt(const fs::path &p,std::streamoff pos) {
    std::fstream f(p,std::ios::in|std::ios::out|std::ios::binary);
    f.seekg(pos); int v=f.get(); f.seekp(pos); f.put(char(v^0x5a));
    check(bool(f),"flip byte");
}
static void ncc_check() {
    gt::Kernel k;
    k.size=128;
    k.variance=0; k.sum_w=0;
    std::array<byte,136> buffer{};
    for(int i=0;i<136;++i) buffer[i]=byte((i*i+i)%251);
    for(int i=0;i<128;++i) {
        float w=i%3?1.f:.5f;
        float p=i%2? -1.f : 1.f;
        k.samples[i]={i,w,p*w}; k.sum_w+=w; k.variance+=w;
    }
    auto ref=gt::scalar_ncc(k,buffer.data()), simd=gt::fast_ncc()(k,buffer.data());
    for(int i=0;i<8;++i) check(std::abs(ref[i]-simd[i])<.0001,"SIMD agreement");
}
int main() try {
    static_assert(sizeof(gt_pose)==56 && sizeof(gt_map_info)==24);
    check(gt_abi_version()==1 && gt_open(nullptr)==nullptr && std::strlen(gt_last_error())>0,
          "ABI error handling");
    gt_close(nullptr); ncc_check();
    Scratch tmp;
    auto path=tmp.dir/fs::path(u8"分层.gmap");
    auto a=terrain(741,513,100),b=terrain(741,513,200);
    gt::build_map(path,2,2.5,[&](unsigned z){return z?b:a;});
    {
        gt::Map map(path);
        Plane region,edges,expected;
        gt::scharr(a,expected);
        for(int j=0;j<3;++j) {
            map.region(0,0,-23,-11,817,548,region,&edges);
            for(int y=0;y<region.h;++y) for(int x=0;x<region.w;++x) {
                check(region.row(y)[x]==a.get(x-23,y-11),"tile clipping and LRU");
                check(edges.row(y)[x]==expected.get(x-23,y-11),"edge seam");
            }
        }
        check(map.level(1,3).width==93 && map.level(1,3).height==65,"mip dimensions");
    }
    {
        auto t=synth::open(path);
        gt_map_info m{}; gt_pose p{};
        check(gt_info(t.get(),&m)==0 && m.layers==2 && m.levels==4 && m.pixels_per_meter==2.5,
              "metadata");
        check(gt_configure(t.get(),1.,0,2)<0 && gt_configure(t.get(),NAN,0,-1)<0,"bad config");
        check(gt_seed(t.get(),-1,500,0,0)<0,"bad seed");
        Crop frame;
        frame.make(a,253.22,256.33);
        check(frame.track(t.get(),0,GT_LOCAL_ONLY).status==GT_LOST,"no local before initialization");
        p=frame.track(t.get(),0);
        coordinate(p,253.22,256.33,0,GT_GLOBAL);
        check(p.heading<17 || p.heading>343,"north arrow");
        for(int i=1;i<=16;++i) {
            double x=253.22+3.15*i, y=256.33-1.22*i;
            frame.make(a,x,y);
            p=frame.track(t.get(),i*.125,GT_LOCAL_ONLY);
            coordinate(p,x,y,0,GT_LOCAL);
        }
        check(gt_predict(t.get(),2.125,&p)==0 && p.status==GT_PREDICTED,"Kalman status");
        coordinate(p,253.22+3.15*17,256.33-1.22*17,0,GT_PREDICTED,.85);
        check(gt_predict(t.get(),3.,&p)==0 && p.status==GT_LOST,"prediction expiry");
        frame.make(b,577.3,312.6);
        p=frame.track(t.get(),2.125);
        coordinate(p,577.3,312.6,1,GT_GLOBAL);
        check(gt_track(t.get(),frame.pixels.data(),160,160,10,3,3.,0,&p)<0,"short stride");
        check(gt_track(t.get(),frame.pixels.data(),160,160,frame.stride,3,0.,0,&p)<0,"time reversal");
        std::fill(frame.pixels.begin(),frame.pixels.end(),64);
        check(frame.track(t.get(),3.).status==GT_LOST,"blank frame rejected");
        for(int fmt:{1,3,4}) {
            Crop f(161,fmt);
            f.make(b,215.2,182.33,1.15,21);
            check(gt_configure(t.get(),1.15,21,1)==0,"fixed transform");
            p=f.track(t.get(),0);
            coordinate(p,215.2,182.33,1,GT_GLOBAL,.7);
        }
        frame.make(a,321,232,1,40);
        check(gt_configure(t.get(),1,NAN,0)==0,"auto angle");
        p=frame.track(t.get(),0);
        coordinate(p,321,232,0,GT_GLOBAL,.75);
        check(std::abs(p.rotation-40)<1.5,"rotation compensation");
        check(gt_seed_pose(t.get(),&p,1.)==0,"transfer relocalization pose");
        coordinate(frame.track(t.get(),1.125,GT_LOCAL_ONLY),321,232,0,GT_LOCAL,.75);
        check(gt_reset(t.get())==0,"reset");
        check(frame.track(t.get(),0.,GT_LOCAL_ONLY).status==GT_LOST,"reset cleared seed");
        gt_cancel(t.get());
        check(gt_track(t.get(),frame.pixels.data(),160,160,frame.stride,3,1.,0,&p)<0,
              "cancellation interrupts a pending scan");
    }
    auto bad=tmp.dir/"bad.gmap";
    fs::copy_file(path,bad);
    corrupt(bad,64);
    check(!gt_open(utf8(bad).c_str()),"bad index");
    corrupt(bad,64);
    corrupt(bad,64+8*32+100);
    bool threw=false;
    try { gt::Map map(bad); Plane q; map.region(0,0,0,0,10,10,q); }
    catch(const std::runtime_error &) {threw=true;}
    check(threw,"tile checksum");
    fs::resize_file(bad,79);
    check(!gt_open(utf8(bad).c_str()),"truncated index");
    gt::build_map(bad,2,1,[&](unsigned){return a;});
    auto t=synth::open(bad); Crop frame;
    frame.make(a,305,210);
    check(frame.track(t.get(),0).status==GT_LOST,"identical layers are ambiguous");
    std::cout<<"Core tests passed: "<<gt::ncc_name()<<", format, tracking, calibration and corruption.\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
