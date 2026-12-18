// Public-ABI, display-independent replay. Atlas crops are generated samples,
// not Windows screenshots. Timing excludes file/decode/render and index build.
#include "tests/synthetic.hpp"
#include "app/capture_cadence.hpp"
#include "overlay/world_pin_gate.hpp"
#include "capture/recovery.hpp"
#include <fstream>
#include <iomanip>
#include <numeric>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 1024
#include <stb/stb_image.h>
namespace {
using namespace synth;
using namespace tg;
using Clock=std::chrono::steady_clock;
void need(bool a,const char* why){if(!a)throw std::runtime_error(why);}
void policies() {
    static_assert(cadence::capture(false,true,false,false).count()==16);
    static_assert(cadence::warm_seconds==.014);
    need(cadence::probe(true,false,true,1.014,1.) && !cadence::probe(true,false,true,1.013,1.),"warm cadence");
    WorldView a;a.width=1920;a.height=1080;a.x=2000;a.y=2400;a.layer=0;a.epoch=3;a.confirmed=96;
    a.score=.91;a.scale=2;a.local_fit=true;a.visible.fill(1);a.measured_time=1.;
    auto b=a;b.measured_time+=.016;b.x+=4.;b.y-=6.;b.scale*=1.008;b.motion_from(a,true,false);
    for(double dt:{-.001,0.,.008,.016,.028,.038,.052,.060,.061,.7}){
        auto p=b.extrapolate(b.measured_time+dt);
        double dx=p.x-b.x,dy=p.y-b.y;
        need(p.measured_time==b.measured_time && p.epoch==b.epoch && p.confirmed==b.confirmed &&
            p.score==b.score && p.visible==b.visible && std::abs(dx)<=std::abs(b.vx)*.028+1e-8 &&
            std::abs(dy)<=std::abs(b.vy)*.028+1e-8,"prediction cap/authority");
        if(dt<=0 || dt>=.06)need(std::abs(dx)+std::abs(dy)<1e-8 && std::abs(p.scale-b.scale)<1e-9,"endpoint");
        else if(dt<=.028)need(std::abs(dx/dt-b.vx)<1e-6 && std::abs(dy/dt-b.vy)<1e-6 &&
            std::abs(std::log(p.scale/b.scale)/dt-b.vs)<1e-7,"subframe derivative");
    }
    auto s=b;s.settled=true;s.motion_from(a,true,true);need(s.vx==0 && s.vs==0 && s.extrapolate(s.measured_time+.01)==s,"static drift");
    for(int i=0;i<6;++i){
        s=b;auto p=a;
        if(i==0)p.epoch++;if(i==1)p.local_fit=false;if(i==2)s.width++;
        if(i==3)s.pending=true;if(i==4)s.measured_time=p.measured_time+.5;
        s.motion_from(p,i!=5,false);need(!s.vx && !s.vy && !s.vs,"discontinuous motion");
    }
    WorldPinMotion gate;
    auto active=[&](std::uint64_t now){return world_pins_interactive(true,false,false,false,now,gate.until);};
    gate.observe(a,a,100);gate.observe(a,a,185);need(active(185),"arm");
    auto pan=a;pan.x+=3.001;gate.observe(pan,pan,190);
    need(!active(190) && !active(274),"moving hit disk");
    gate.observe(pan,pan,225);need(active(275),"identical projection did not rearm");
    auto zoom=pan;zoom.scale*=1.0051;gate.observe(zoom,zoom,280);need(!active(364) && active(365),"zoom guard");
    auto small=zoom;small.x+=1.;gate.observe(small,small,400);need(active(400),"stationary tolerance");
    auto pred=small;pred.x+=3.;gate.observe(small,pred,401);need(!active(401),"presentation-only drift guard");
    for(int mask=0;mask<16;++mask)need(world_pins_interactive(mask&1,mask&2,mask&4,mask&8,100,0)==(mask==1),"pin gates");
    constexpr unsigned long ex=0x082000a8,ws=0x88000000;
    need(safe_overlap(true,true,0x11,ex,true,ws),"verified passive DComp");
    for(unsigned long bit:{0x08UL,0x20UL,0x80UL,0x200000UL,0x8000000UL})
        need(!safe_overlap(true,true,0x11,ex^bit,true,ws),"wrong DComp style");
    need(!safe_overlap(false,true,0x11,ex,true,ws) && !safe_overlap(true,false,0x11,ex,true,ws) &&
        !safe_overlap(true,true,0,ex,true,ws) && !safe_overlap(true,true,0x11,ex,false,ws) &&
        !safe_overlap(true,true,0x11,ex,true,0x80000000UL) && !safe_overlap(true,true,0x11,ex|0x80000UL,true,ws),
        "affinity/owner/identity/disabled");
}
struct Raster {
    Plane base;
    explicit Raster(const fs::path &file){
        gt::Map map(file);auto h=map.info();map.region(0,0,0,0,h.width,h.height,base);
    }
    Plane sample(double cx,double cy,double scale) const {
        Plane p;p.init(256,256);
        // Independent renderer from level-zero pixels. Use area sampling to
        // resist aliasing when many atlas pixels contribute to one crop pixel.
        const double d=scale>1.?scale*.28:0;
        for(int y=0;y<256;++y)for(int x=0;x<256;++x) {
            auto u=cx+(x-127.5)*scale,v=cy+(y-127.5)*scale;
            auto lum=(base.bilinear(u-d,v-d)+base.bilinear(u+d,v-d)+base.bilinear(u-d,v+d)+base.bilinear(u+d,v+d))*.25;
            p.row(y)[x]=byte(std::lround(15+.90*lum));
        }
        return p;
    }
};
struct Stream {
    Handle t;double stamp{};
    explicit Stream(const fs::path &map):t(synth::open(map)){reset();}
    void reset(){check(gt_bigmap_reset(t.get())==0,"reset");stamp=1.;}
    gt_bigmap_pose get(const Plane &p,int flags,double *ms=nullptr){
        gt_bigmap_pose a{};stamp+=.016;auto start=Clock::now();
        int rc=gt_bigmap_track(t.get(),p.data.data(),256,256,256,GT_GRAY8,stamp,flags,&a);
        if(ms)*ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        check(!rc,"track");return a;
    }
};
bool accepted(const gt_bigmap_pose &p,int status,double x,double y,double s){
    return p.status==status && p.layer==0 && std::hypot(p.x-x,p.y-y)<=6 && std::abs(p.scale/s-1.)<.015;
}
void cold_warm(const char *tag,const Raster &r,Stream &t,double x,double y) {
    int failed=0;
    for(double s:{.55,.75,1.,1.3,2.,4.,8.,14.}){
        t.reset();auto p=t.get(r.sample(x,y,s),GT_GLOBAL_ONLY);
        std::cout<<tag<<" cold scale="<<s<<" status="<<p.status<<" error_atlas="<<std::hypot(p.x-x,p.y-y)
                 <<" scale_error_pct="<<100*std::abs(p.scale/s-1.)<<" score="<<p.score<<'\n';
        failed+=!accepted(p,GT_GLOBAL,x,y,s);
    }
    t.reset();need(accepted(t.get(r.sample(x,y,4),GT_GLOBAL_ONLY),GT_GLOBAL,x,y,4),"flick seed");
    auto wide=t.get(r.sample(x+80,y,4),GT_LOCAL_ONLY);
    std::cout<<tag<<" flick_atlas_px=80 crop_px=20 required_local status="<<wide.status<<" error_atlas="<<std::hypot(wide.x-x-80,wide.y-y)<<'\n';
    need(accepted(wide,GT_LOCAL,x+80,y,4),"80 atlas px local recovery");
    t.reset();need(accepted(t.get(r.sample(x,y,4),GT_GLOBAL_ONLY),GT_GLOBAL,x,y,4),"continuous initial global");
    double max_e=0,max_se=0;int local_bad=0,loss=0;
    constexpr int frames=96;
    double last=.6;
    for(int i=1;i<=frames;++i){
        double s=4*std::pow(.6/4.,double(i)/frames);
        x+=1.3*s;y-=.65*s;auto p=t.get(r.sample(x,y,s),GT_LOCAL_ONLY);
        max_e=std::max(max_e,std::hypot(p.x-x,p.y-y));max_se=std::max(max_se,100*std::abs(p.scale/s-1.));
        local_bad+=!accepted(p,GT_LOCAL,x,y,s);loss+=p.status!=GT_LOCAL;last=s;
    }
    std::cout<<tag<<" continuous=4.00->0.60 local_frames="<<frames<<" lost="<<loss<<" failed_accuracy="<<local_bad
             <<" max_error_atlas="<<max_e<<" max_scale_error_pct="<<max_se<<'\n';
    x+=80*last;auto flick=r.sample(x,y,last);auto p=t.get(flick,GT_LOCAL_ONLY);
    bool recovered=accepted(p,GT_LOCAL,x,y,last);
    std::cout<<tag<<" flick_crop_px=80 required_local status="<<p.status
             <<" error_atlas="<<std::hypot(p.x-x,p.y-y)<<" accepted="<<recovered<<'\n';
    // A cut far outside both local recovery radii must not produce a stale fix.
    // A new global proof on this unrelated location can legitimately relock.
    x+=710;y-=315;auto cut=r.sample(x,y,last);auto wrong=t.get(cut,GT_LOCAL_ONLY);
    auto back=t.get(cut,GT_GLOBAL_ONLY);
    need(wrong.status==GT_LOST && accepted(back,GT_GLOBAL,x,y,last),"distant cut and global relock");
    std::cout<<tag<<" distant_cut=LOST->GLOBAL error_atlas="<<std::hypot(back.x-x,back.y-y)<<'\n';
    need(!failed && !local_bad && recovered,"cold/continuous/flick acceptance");
}
void nonmap(const fs::path &dir,const Raster &r,Stream &t) {
    int count=0;
    for(auto filename:{"neg_3d_beach.png","neg_3d_snow.png","flat","noise"}){
        Plane px;px.init(256,256);
        if(std::string_view(filename).ends_with(".png")){
            auto file=dir/filename;auto n=fs::file_size(file);need(n<=4*1024*1024,"fixture size");
            std::vector<byte> bytes(n);std::ifstream f(file,std::ios::binary);
            need(bool(f.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(n))),"fixture read");
            int w{},h{},c{};std::unique_ptr<byte,decltype(&stbi_image_free)> b(stbi_load_from_memory(bytes.data(),int(n),&w,&h,&c,1),stbi_image_free);
            need(b && w==256 && h==256,"actual supplied nonmap PNG");std::copy_n(b.get(),256*256,px.data.begin());
        } else if(std::string_view(filename)=="noise"){std::mt19937 rng(3737);for(auto &v:px.data)v=byte(rng());}
        else std::fill(px.data.begin(),px.data.end(),130);
        for(int mode:{GT_LOCAL_ONLY,GT_GLOBAL_ONLY}){
            t.reset();
            if(mode==GT_LOCAL_ONLY)need(accepted(t.get(r.sample(3850,2550,4.),GT_GLOBAL_ONLY),GT_GLOBAL,3850,2550,4.),"warm negative seed");
            auto p=t.get(px,mode);need(p.status==GT_LOST && p.layer==-1 && std::isnan(p.x) && std::isnan(p.y),"false lock");++count;
        }
    }
    std::cout<<"negative_local_and_global_checks="<<count<<" false_locks=0\n";
}
void bench(const Raster &r,Stream &t,double x,double y,bool strict=false) {
    std::vector<double> times;t.reset();need(accepted(t.get(r.sample(x,y,4),GT_GLOBAL_ONLY),GT_GLOBAL,x,y,4),"bench seed");
    for(int i=1;i<=128;++i){
        x+=4.1;y-=2.15;double s=4*std::exp(.025*std::sin(i*.07));auto crop=r.sample(x,y,s);
        double ms;need(accepted(t.get(crop,GT_LOCAL_ONLY,&ms),GT_LOCAL,x,y,s),"bench accuracy");times.push_back(ms);
    }
    auto mean=std::accumulate(times.begin(),times.end(),0.)/times.size();std::sort(times.begin(),times.end());
    auto pct=[&](int p){return times[(times.size()*p+99)/100-1];};
    std::cout<<"smooth_benchmark frames="<<times.size()<<" mean_ms="<<mean<<" p50_ms="<<pct(50)<<" p95_ms="<<pct(95)<<" max_ms="<<times.back()<<'\n';
    if(strict)need(mean<5.,"mean local-only > 5ms");
}
Plane synthetic(){
    constexpr int n=3904; // full field of view at scale 14, independent seeded multiscale terrain
    Plane base;base.init(n,n);std::mt19937 rng(20201220);
    std::array<Plane,4> bands;constexpr int pitch[]{3,12,48,140};
    for(int i=0;i<4;++i){bands[i].init(n/pitch[i]+2,n/pitch[i]+2);for(auto &b:bands[i].data)b=byte(rng());}
    for(int y=0;y<n;++y)for(int x=0;x<n;++x) {
        double v=0;constexpr double weight[]{.26,.27,.26,.20};
        for(int i=0;i<4;++i)v+=weight[i]*bands[i].bilinear(x/double(pitch[i]),y/double(pitch[i]));
        base.row(y)[x]=byte(std::clamp(v+(std::fmod(v,33.)<2.8?20.:0.),0.,255.));
    }
    return base;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t **argv)
#else
int main(int argc,char **argv)
#endif
try {
    std::cout<<std::fixed<<std::setprecision(5);
    policies();Scratch scratch;
    if(argc==4 && (fs::path(argv[3])=="--bench-only" || fs::path(argv[3])=="--enforce-5ms")){
        Raster r(argv[2]);Stream t(argv[2]);bench(r,t,3850,2550,fs::path(argv[3])=="--enforce-5ms");return 0;
    }
    need(argc==1 || argc==3,"usage: R20 [fixture_dir full_atlas]");
    auto file=scratch.dir/"generated.gmap";
    gt::build_map(file,1,1,[](unsigned){return synthetic();});
    {Raster r(file);Stream t(file);cold_warm("seeded-synthetic",r,t,1952,1952);}
    if(argc==3) {
        Raster r(argv[2]);need(r.base.w==7936 && r.base.h==4864,"full Snezhnaya atlas");Stream t(argv[2]);
        cold_warm("full-atlas-derived",r,t,3850,2550);nonmap(argv[1],r,t);bench(r,t,3850,2550);
    } else std::cout<<"external atlas/3D fixtures not configured; synthetic and policy coverage only\n";
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
