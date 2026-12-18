// The two sizes are nested crops of one P02 frame. This is a calibration
// regression, not independent gameplay ground truth or a field error rate.
#include "tests/synthetic.hpp"
#include "detector/detector.hpp"
#include "tracker/preprocess.hpp"
#include <fstream>
#include <iomanip>
#include <nlohmann/json.hpp>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb/stb_image.h>

namespace {
using namespace synth;
using Json=nlohmann::json;
struct Pixels {
    int w{},h{},ch{};
    std::vector<byte> data;
    Pixels(const fs::path &p,int channels=3):ch(channels) {
        auto n=fs::file_size(p);
        check(n && n<4*1024*1024,"unexpected fixture size");
        std::vector<byte> bytes(n);
        std::ifstream src(p,std::ios::binary);
        check(bool(src.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(n))),"read fixture");
        int raw{};
        std::unique_ptr<byte,decltype(&stbi_image_free)> buf(
            stbi_load_from_memory(bytes.data(),int(n),&w,&h,&raw,ch),stbi_image_free);
        check(buf && w>0 && h>0 && w<=1024 && h<=1024,"invalid calibration PNG");
        data.assign(buf.get(),buf.get()+w*h*ch);
    }
    void swap_rb() {
        check(ch>=3,"color conversion");
        for(std::size_t i=0;i<data.size();i+=ch) std::swap(data[i],data[i+2]);
    }
    gt_pose track(gt_tracker *t,int format,double time=0,int mode=GT_GLOBAL_ONLY) const {
        gt_pose p{};
        check(!gt_track(t,data.data(),w,h,w*ch,format,time,mode,&p),"tracking fixture");
        return p;
    }
    gt::Frame frame() const {return {data.data(),w,h,w*ch,ch,ch==3};}
};

Handle configured(const fs::path &map,double scale,bool search) {
    auto t=synth::open(map);
    check(!gt_configure(t.get(),scale,0,-1),"configure without a seed");
    check(!gt_set_scale_search(t.get(),int(search)),"scale search");
    return t;
}
void expect_lost(const fs::path &map,const Pixels &image,double scale,bool search) {
    auto t=configured(map,scale,search);
    auto p=image.track(t.get(),GT_RGB8);
    check(p.status==GT_LOST && std::isnan(p.x) && std::isnan(p.heading),"negative global lock");
}
void run_map(const fs::path &map,const fs::path &dir,const Json &sample,bool full) {
    const auto &reference=sample.at(full?"true_pos_in_full_map":"true_pos_in_patch");
    auto error=[&](const gt_pose &p){return std::hypot(p.x-reference.at(0).get<double>(),
                                                      p.y-reference.at(1).get<double>());};
    double exact=sample.at("video_scale_640x360_enlarged");
    double nominal=sample.at("estimated_live_1080p_scale_240x240");
    for(auto key:{"file_inner140","file_full184"}) {
        auto image=dir/sample.at(key).get<std::string>();
        Pixels rgb(image),bgra(image,4),bgr=rgb;
        bgra.swap_rb();bgr.swap_rb();
        check(rgb.w==rgb.h && (rgb.w==140 || rgb.w==184),"unexpected sample dimensions");
        check(std::isfinite(gt::cyan_heading(rgb.frame())),"missing central cyan arrow");
        auto clock=[](){return std::chrono::steady_clock::now();};
        for(bool search:{false,true}) {
            double start=search?nominal:exact;
            auto t=configured(map,start,search);
            // No call to gt_seed or gt_seed_pose prior to the first lock.
            auto now=clock();
            auto p=rgb.track(t.get(),GT_RGB8);
            double ms=std::chrono::duration<double,std::milli>(clock()-now).count();
            std::cout<<(full?"full":"patch")<<" size="<<rgb.w<<" configured="<<start
                     <<" search="<<search<<" status="<<p.status<<" center="<<p.x<<","<<p.y
                     <<" error_px="<<error(p)<<" ncc="<<p.score<<" scale="<<p.scale
                     <<" heading="<<p.heading<<" first_global_ms="<<ms<<'\n';
            check(p.status==GT_GLOBAL && p.layer==0 && error(p)<=2.5 &&
                  std::isfinite(p.heading) && p.score>=.75,"unseeded P02 global");
            check(std::abs(p.scale-(search?nominal*1.16:exact))<1e-8,"wrong scale chosen");
            auto local=bgra.track(t.get(),GT_BGRA8,.125,GT_LOCAL_ONLY);
            check(local.status==GT_LOCAL && local.scale==p.scale && error(local)<=2.5,"scale not retained");
            auto automatic=configured(map,start,search);
            check(!gt_configure(automatic.get(),start,NAN,-1) &&
                  !gt_set_scale_search(automatic.get(),int(search)),"auto orientation");
            auto rotated=bgra.track(automatic.get(),GT_BGRA8);
            check(rotated.status==GT_GLOBAL && error(rotated)<=2.5 &&
                  std::abs(std::remainder(rotated.rotation,360.))<2,"optional auto angle north-up");
            auto other=configured(map,start,search);
            auto q=bgra.track(other.get(),GT_BGRA8);
            check(q.status==GT_GLOBAL && std::abs(q.heading-p.heading)<1e-5 &&
                  std::hypot(p.x-q.x,p.y-q.y)<1e-5 && std::abs(q.score-p.score)<1e-5,"RGB/BGRA parity");
            auto worker=configured(map,start,search);
            check(!gt_seed_pose(worker.get(),&p,0),"worker handoff");
            auto from_worker=bgr.track(worker.get(),GT_BGR8,.125,GT_LOCAL_ONLY);
            check(from_worker.status==GT_LOCAL && from_worker.scale==p.scale &&
                  error(from_worker)<=2.5 && std::abs(from_worker.heading-p.heading)<1e-5,"legacy BGR");
            auto invalid=p;invalid.scale=nominal*1.55;
            check(gt_seed_pose(worker.get(),&invalid,.25)<0,"out-of-policy scale accepted");
            check(!gt_reset(worker.get()),"reset");
            auto clear=rgb.track(worker.get(),GT_RGB8,0,GT_LOCAL_ONLY);
            check(clear.status==GT_LOST && clear.scale==start,"reset leaked cached scale");
        }
        auto flat=rgb;
        std::fill(flat.data.begin(),flat.data.end(),224);
        expect_lost(map,flat,nominal,true);
        std::fill(flat.data.begin(),flat.data.end(),0);
        expect_lost(map,flat,exact,false);
        for(int y=0;y<rgb.h;++y)
            for(int x=0;x<rgb.w/2;++x) for(int c=0;c<3;++c)
                std::swap(rgb.data[(y*rgb.w+x)*3+c],rgb.data[(y*rgb.w+rgb.w-1-x)*3+c]);
        expect_lost(map,rgb,nominal,true);
    }
    Pixels snow(dir/"minimap_140_p02_150s_snow_indoor.png");
    expect_lost(map,snow,nominal,true);
    expect_lost(map,snow,exact,false);
    gt::Query query;
    query.process(snow.frame(),1.,0,0);
    auto used=std::count_if(query.weight[0].data.begin(),query.weight[0].data.end(),
                            [](byte w){return w!=0;});
    check(query.bright && used>snow.w*snow.h*.51,"snow masked wholesale");
    std::cout<<(full?"full":"patch")<<" snow_keep="<<used
             <<" black/white, mirrored, snow all GT_LOST\n";
}
void chest_visuals(const fs::path &dir) {
    Pixels real(dir/"real_prompt_chest_300x120.png",4),feed(dir/"real_loot_chest_300x200.png",4);
    check(real.w==300 && real.h==120 && feed.w==300 && feed.h==200,"chest sample dimensions");
    real.swap_rb();feed.swap_rb();
    auto a=std::make_unique<tg::CaptureFrame>();
    a->aux_fresh=true;a->aux_target=4;
    std::copy(real.data.begin(),real.data.end(),a->prompt.bgra.begin());
    std::copy(feed.data.begin(),feed.data.end(),a->loot.bgra.begin());
    auto visual=tg::chest_loot_evidence(a->loot);
    std::cout<<"real static crops: white_chest="<<tg::white_chest_prompt(a->prompt)
             <<" rose="<<visual.rose_pixels<<" violet="<<visual.violet_pixels
             <<" text_bands="<<visual.text_bands<<'\n';
    check(tg::white_chest_prompt(a->prompt),"white chest on dark F bar");
    check(visual.pink() && visual.violet_pixels>25 && visual.crowded(),"real pink/violet loot cues");
    // Synthetic NPC head/shoulders under the SAME actual F key and bar.
    auto npc=a->prompt;
    for(int y=39;y<=59;++y) for(int x=81;x<=105;++x) {
        int dx=x-93,dy=y-46;
        bool bust=dx*dx+dy*dy<=20 || (y>=52 && 3*dx*dx+8*(y-59)*(y-59)<380);
        std::fill_n(npc.at(x,y),3,bust?242:55);
    }
    check(!tg::white_chest_prompt(npc),"white NPC misclassified");
    auto flat=npc;
    for(int y=39;y<=59;++y) for(int x=81;x<=105;++x) std::fill_n(flat.at(x,y),3,235);
    check(!tg::white_chest_prompt(flat),"flat white badge misclassified");
    // There is no real ordered sequence. These controlled episodes test the
    // temporal contract, not the success rate of auto-marking in a game.
    for(int kind=0;kind<6;++kind) {
        tg::Detector detector;
        tg::Target target{4,tg::Kind::chest,5.};
        auto single=[&] {
            for(int y=70;y<92;++y) for(int x=0;x<22;++x) {
                auto *p=a->loot.at(24+x,y);
                p[0]=150;p[1]=88;p[2]=236;p[3]=255; // rose against dark glass
                if(x%5<3) std::fill_n(a->loot.at(98+x,y),3,239);
            }
        };
        a->time=1.;
        a->loot.bgra.fill(0);
        if(kind==4) single(); // an old row cannot be replayed as new
        if(kind==1) a->prompt=npc;
        else std::copy(real.data.begin(),real.data.end(),a->prompt.bgra.begin());
        check(detector.observe(target,*a)<0,"first interaction frame marked");
        if(kind!=2) {
            a->time+=.125;
            check(detector.observe(target,*a)<0,"prompt alone marked");
        }
        a->time+=.125;
        a->prompt.bgra.fill(0);
        check(detector.observe(target,*a)<0,"disappearance alone marked");
        a->time+=.125;
        if(kind==3) std::copy(feed.data.begin(),feed.data.end(),a->loot.bgra.begin());
        else if(kind!=5) single();
        check(detector.observe(target,*a)==(kind==0?4:-1),"controlled chest temporal regression");
        a->time+=.125;
        check(detector.observe(target,*a)<0,"duplicate mark");
    }
    std::cout<<"controlled episodes: 1 fresh rose row marked; NPC, one-frame, actual burst, old, missing all vetoed\n";
}
void icon_masks(const fs::path &dir) {
    Pixels image(dir/"minimap_140_p02_75s.png");
    gt::Query q;
    q.process(image.frame(),1.,0,0);
    auto masked=[&](int x,int y){return q.weight[0].row(q.radius+y-70)[q.radius+x-70]==0;};
    // Fixture landmarks are used only to audit the preprocessing mask.
    check(masked(70,70) && masked(96,17) && masked(32,117),"unmasked arrow, star or beacon");
    check(!masked(50,50),"water erased");
    Pixels b(image);b.swap_rb();
    gt::Query legacy;
    legacy.process({b.data.data(),b.w,b.h,3*b.w,3},1.,0,0);
    check(legacy.gray[0].data==q.gray[0].data && legacy.weight[0].data==q.weight[0].data,
          "fast-path channel parity");
}
} // namespace
#ifdef _WIN32
int wmain(int argc,wchar_t **argv) try {
#else
int main(int argc,char **argv) try {
#endif
    using namespace synth;
    check(argc==2 || argc==3,"usage: r5-calibration FIXTURES [FULL.gmap]");
    fs::path dir=argv[1];
    std::ifstream stream(dir/"real_genshin7_calibration.json");
    auto meta=Json::parse(stream);
    auto sample=meta.at("minimap_sample_75s");
    auto patch=meta.at("map_patch");
    double ppm=patch.at("pixels_per_meter");
    std::cout<<std::fixed<<std::setprecision(5);
    if(argc==3) {
        run_map(argv[2],dir,sample,true);
        return 0;
    }
    icon_masks(dir);
    chest_visuals(dir);
    Pixels a(dir/patch.at("file").get<std::string>());
    Plane map;map.init(a.w,a.h);
    for(int i=0;i<a.w*a.h;++i)
        map.data[i]=gt::luminance(a.data[3*i],a.data[3*i+1],a.data[3*i+2]);
    Scratch tmp;
    auto file=tmp.dir/"calibration.gmap";
    gt::build_map(file,1,ppm,[&](unsigned){return map;});
    run_map(file,dir,sample,false);
    // Two copies of one map are ambiguous. The top-right crop is real but
    // excludes the reference coast. Both should abstain at every retry.
    Plane wrong;wrong.init(map.w/2,map.h/3);
    for(int y=0;y<wrong.h;++y) std::copy_n(map.row(y)+map.w/2,wrong.w,wrong.row(y));
    auto other=tmp.dir/"wrong.gmap",duplicate=tmp.dir/"duplicate.gmap";
    gt::build_map(other,1,ppm,[&](unsigned){return wrong;});
    gt::build_map(duplicate,2,ppm,[&](unsigned){return map;});
    for(auto name:{"file_inner140","file_full184"}) {
        Pixels image(dir/sample.at(name).get<std::string>());
        for(auto path:{other,duplicate}) {
            expect_lost(path,image,1.65,false);
            expect_lost(path,image,1.43,true);
        }
    }
    std::cout<<"wrong atlas, duplicate layers: all GT_LOST\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
