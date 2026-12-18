// Replay the exact separately supplied R8 fixture crops through the public ABI.
// A latency miss is visible and can be enforced on a pinned acceptance runner.
#include "tests/synthetic.hpp"
#include "app/capture_cadence.hpp"
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <nlohmann/json.hpp>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 1024
#include <stb/stb_image.h>
namespace {
using namespace synth;
using J=nlohmann::json;
static_assert(sizeof(gt_pose)==56 && offsetof(gt_pose,layer)==48);
static_assert(sizeof(gt_bigmap_pose)==40 && offsetof(gt_bigmap_pose,status)==36);
constexpr bool accepted(double center,double scale){ return center<=6. && scale<1.5; }
struct Pixels {
    int w{},h{};
    std::vector<byte> bgra;
    explicit Pixels(const fs::path& path) {
        const auto size=fs::file_size(path);
        check(size>0 && size<=4*1024*1024,"PNG size");
        std::vector<byte> bytes(size);
        std::ifstream f(path,std::ios::binary);
        check(bool(f.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(size))),"read PNG");
        int channels{};
        std::unique_ptr<byte,decltype(&stbi_image_free)> px(
            stbi_load_from_memory(bytes.data(),int(size),&w,&h,&channels,4),stbi_image_free);
        check(px && w>0 && h>0 && w<=1024 && h<=1024,"PNG decode");
        bgra.assign(px.get(),px.get()+std::size_t(w)*h*4);
        for(std::size_t j=0;j<bgra.size();j+=4) std::swap(bgra[j],bgra[j+2]);
    }
};
J json(const fs::path& p) { std::ifstream f(p); return J::parse(f); }
std::string png_name(std::string s) {
    if(!s.ends_with(".png")) s+=".png";
    check(fs::path(s).filename()==fs::path(s),"fixture filename");
    return s;
}
bool run(const fs::path& dir,const fs::path& file,bool strict_latency,bool r10_warm) {
    const auto m=json(dir/"manifest.json"), r7=json(dir/"real_live_r7_calibration.json");
    auto t=synth::open(file);
    gt_map_info mi{};
    check(!gt_info(t.get(),&mi) && mi.width==7936 && mi.height==4864 && mi.layers==1,"wrong atlas dimensions");
    check(gt_abi_version()==1,"ABI version change");
    check(m.at("bigmap_cases").size()==6 && m.at("bigmap_pan_seq").size()==6 &&
          m.at("bigmap_negatives").size()==2 && m.at("minimap_brightness_cases").size()==3 &&
          r7.at("samples").size()==2,"wrong manifest coverage");
    unsigned bad=0, cold_slow=0, local_slow=0;
    auto big=[&](const std::string& name, int flag, double time,const J* truth) {
        const Pixels p(dir/png_name(name));
        check(p.w==256 && p.h==256,"expected 256-square world crop");
        gt_bigmap_pose po{};
        const auto start=std::chrono::steady_clock::now();
        const auto rc=gt_bigmap_track(t.get(),p.bgra.data(),p.w,p.h,p.w*4,GT_BGRA8,time,flag,&po);
        const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        double err=std::numeric_limits<double>::quiet_NaN(), se=err;
        bool pass=rc==0;
        if(truth) {
            const double x=truth->at("cx"), y=truth->at("cy"), scale=truth->at("scale");
            err=std::hypot(po.x-x,po.y-y);
            se=100.*std::abs(po.scale/scale-1.);
            pass=pass && po.status==(flag==GT_LOCAL_ONLY?GT_LOCAL:GT_GLOBAL) &&
                 po.layer==0 && accepted(err,se);
            if(flag==GT_LOCAL_ONLY && ms>=5.) ++local_slow;
            if(flag==GT_GLOBAL_ONLY && ms>=120.) ++cold_slow;
        } else {
            pass=pass&&po.status==GT_LOST&&po.layer==-1&&std::isnan(po.x)&&std::isnan(po.y);
        }
        if(!pass) ++bad;
        std::cout<<(truth?(flag==GT_LOCAL_ONLY?"world-local":"world-cold"):"world-negative")
                 <<','<<name<<','<<po.status<<','<<err<<','<<se<<','<<ms<<','<<po.score
                 <<','<<po.x<<','<<po.y<<','<<po.scale<<','<<(pass?"OK":"FAIL")<<'\n';
    };
    std::cout<<std::fixed<<std::setprecision(6)
             <<"test,name,status,center_error_px,scale_error_pct,ms,score,x,y,scale,result\n";
    {
        const auto init=std::chrono::steady_clock::now();
        check(!gt_bigmap_reset(t.get()),"world index preparation");
        const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-init).count();
        std::cout<<"world-index,full-atlas,0,nan,nan,"<<ms<<",nan,nan,nan,nan,OK"<<'\n';
    }
    for(const auto& row:m.at("bigmap_cases")) {
        check(!gt_bigmap_reset(t.get()),"world reset");
        big(row.at("name"),GT_GLOBAL_ONLY,1.,&row);
    }
    check(!gt_bigmap_reset(t.get()),"world reset for sequence");
    const auto& sequence=m.at("bigmap_pan_seq");
    big(sequence[0].at("name"),GT_GLOBAL_ONLY,1.,&sequence[0]);
    double now=1.;
    for(const auto& row:sequence) {
        now+=r10_warm?std::chrono::duration<double>(tg::cadence::capture(false,true,false)).count():.070;
        big(row.at("name"),GT_LOCAL_ONLY,now,&row);
    }
    for(const auto& name:m.at("bigmap_negatives")) {
        check(!gt_bigmap_reset(t.get()),"world reset for negative");
        big(name,GT_GLOBAL_ONLY,1.,nullptr);
    }
    check(!gt_bigmap_reset(t.get()),"world reset for blank");
    {
        const std::vector<byte> blank(256*256*4,255);
        gt_bigmap_pose po{};
        const int rc=gt_bigmap_track(t.get(),blank.data(),256,256,1024,GT_BGRA8,1.,GT_GLOBAL_ONLY,&po);
        if(rc||po.status!=GT_LOST||po.layer!=-1||!std::isnan(po.x)||!std::isnan(po.y)) ++bad;
    }
    auto mini=[&](const std::string& name,double x,double y,double scale,bool runtime_default) {
        auto h=synth::open(file);
        check(!gt_configure(h.get(),scale,0,-1) && !gt_set_scale_search(h.get(),1),"mini config");
        const Pixels p(dir/png_name(name));
        check(p.w==240 && p.h==240,"expected 240-square minimap crop");
        gt_pose po{};
        const auto start=std::chrono::steady_clock::now();
        const auto rc=gt_track(h.get(),p.bgra.data(),p.w,p.h,p.w*4,GT_BGRA8,1.,GT_GLOBAL_ONLY,&po);
        const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        const double err=std::hypot(po.x-x,po.y-y);
        const bool pass=!rc && po.status==GT_GLOBAL && po.layer==0 && err<3.;
        if(!pass) ++bad;
        std::cout<<(runtime_default?"minimap-default,":"minimap,")<<name<<','<<po.status<<','<<err<<",nan,"<<ms<<','<<po.score
                 <<','<<po.x<<','<<po.y<<','<<po.scale<<','<<(pass?"OK":"FAIL")<<'\n';
    };
    for(const auto& row:r7.at("samples")) {
        const auto& pos=row.at("true_pos_full_map");
        mini(row.at("file"),pos[0],pos[1],row.at("scale"),false);
        mini(row.at("file"),pos[0],pos[1],1.43,true);
    }
    for(const auto& row:m.at("minimap_brightness_cases")) {
        mini(row.at("name"),row.at("x"),row.at("y"),row.at("scale"),false);
        mini(row.at("name"),row.at("x"),row.at("y"),1.43,true);
    }
    std::cout<<"accuracy_or_safety_failures="<<bad
             <<" latency_over_target_cold="<<cold_slow<<"/7 local="<<local_slow<<"/6\n";
    return !bad && (!strict_latency || (!cold_slow && !local_slow));
}
} // namespace
#ifdef _WIN32
int wmain(int argc,wchar_t** argv)
#else
int main(int argc,char** argv)
#endif
try {
    bool strict=false,warm=false;
    for(int i=3;i<argc;++i) {
        const synth::fs::path arg(argv[i]);
        if(arg=="--enforce-latency" && !strict) strict=true;
        else if(arg=="--r10-warm" && !warm) warm=true;
        else {std::cerr<<"unknown or repeated option\n";return 2;}
    }
    if(argc<3) {
        std::cerr<<"usage: tg-r8-live FIXTURES ATLAS [--enforce-latency] [--r10-warm]\n";
        return 2;
    }
    return run(synth::fs::path(argv[1]),synth::fs::path(argv[2]),strict,warm)?0:1;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 2; }
