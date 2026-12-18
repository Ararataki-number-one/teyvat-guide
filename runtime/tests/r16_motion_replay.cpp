#include "tests/synthetic.hpp"
#include "app/tracking_feedback.hpp"
#include <cmath>
#include <fstream>
#include <iomanip>
#include <nlohmann/json.hpp>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 1024
#include <stb/stb_image.h>

namespace {
using namespace synth;
using J=nlohmann::json;
struct Pixels {
    int w{},h{};
    std::vector<byte> bgra;
    explicit Pixels(const fs::path &dir,std::string name) {
        if(!name.ends_with(".png")) name+=".png";
        check(fs::path(name).filename()==fs::path(name),"fixture basename");
        const auto p=dir/name;
        const auto n=fs::file_size(p);check(n>0 && n<=4*1024*1024,"fixture bounds");
        std::vector<byte> bytes(n);
        std::ifstream f(p,std::ios::binary);
        check(bool(f.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(n))),"fixture read");
        int channels{};
        std::unique_ptr<byte,decltype(&stbi_image_free)> image(
            stbi_load_from_memory(bytes.data(),int(n),&w,&h,&channels,4),stbi_image_free);
        check(image && w==h && (w==240 || w==256),"square fixture decode");
        bgra.assign(image.get(),image.get()+std::size_t(w)*h*4);
        for(size_t j=0;j<bgra.size();j+=4) std::swap(bgra[j],bgra[j+2]);
    }
};
void seeds(const fs::path &dir,const fs::path &map) {
    auto j=J::parse(std::ifstream(dir/"real_live_r7_calibration.json"));
    for(const auto &row:j.at("samples")) {
        const Pixels px(dir,row.at("file").get<std::string>());
        auto t=synth::open(map);
        const double s=row.at("scale");
        const double x=row.at("true_pos_full_map").at(0),y=row.at("true_pos_full_map").at(1);
        check(!gt_configure(t.get(),s,0,-1),"minimap configure");
        gt_pose anchor{};
        check(!gt_track(t.get(),px.bgra.data(),240,240,960,GT_BGRA8,1.,GT_GLOBAL_ONLY,&anchor) &&
              anchor.status==GT_GLOBAL && std::hypot(anchor.x-x,anchor.y-y)<=3.,"atlas anchor");
        // The captured game image is real; the known test displacement is
        // simulated by lagging the seed by 25 input pixels at actual zoom.
        // Include both axes and diagonals so one lucky search cannot pass.
        gt_pose measured{};
        for(int q=0;q<8;++q) {
            const double dir=q*std::acos(-1.)/4.;
            gt_pose seed=anchor,found{};
            seed.x-=25.*seed.scale*std::cos(dir);seed.y-=25.*seed.scale*std::sin(dir);
            check(!gt_seed_pose(t.get(),&seed,3.+q),"minimap seed");
            const auto start=std::chrono::steady_clock::now();
            const auto rc=gt_track(t.get(),px.bgra.data(),240,240,960,GT_BGRA8,3.20+q,GT_LOCAL_ONLY,&found);
            const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            const double error=std::hypot(found.x-x,found.y-y);
            std::cout<<"seed "<<row.at("file").get<std::string>()<<" direction="<<q
                     <<" status="<<found.status<<" score="<<found.score<<" error_atlas_px="<<error<<" ms="<<ms<<'\n';
            check(!rc && found.status==GT_LOCAL && found.layer==0 && error<3.5,"first-frame 25-pixel handoff");
            measured=found;
        }
        tg::MinimapResume return_hint;
        return_hint.measured(measured,10.,px.bgra.data());
        return_hint.world(10.1);return_hint.world(69.60);
        auto hint=return_hint.take(69.70);
        check(bool(hint),"resume hint survives 59.7s");
        check(!gt_seed_pose(t.get(),&*hint,69.625),"resume seed");
        const auto start=std::chrono::steady_clock::now();
        gt_pose carried{};
        check(!gt_track(t.get(),px.bgra.data(),240,240,960,GT_BGRA8,69.70,GT_LOCAL_ONLY,&carried) &&
              return_hint.confirmed(carried,*hint,px.bgra.data()),"first measured return frame verifies after Big Map");
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        auto other=carried;other.x+=25.;
        check(!return_hint.confirmed(other,*hint,px.bgra.data()),"do not accept teleport-sized mismatch");
        std::cout<<"resume "<<row.at("file").get<std::string>()<<" elapsed_s=59.7 status="<<carried.status<<" ms="<<ms<<'\n';
    }
}
void world(const fs::path &dir,const fs::path &map) {
    const auto j=J::parse(std::ifstream(dir/"manifest.json"));
    auto t=synth::open(map);check(!gt_bigmap_reset(t.get()),"bigmap prepare");
    double stamp=1.;
    auto probe=[&](const Pixels &px,int flags,gt_bigmap_pose &pose) {
        check(!gt_bigmap_track(t.get(),px.bgra.data(),256,256,1024,GT_BGRA8,stamp,flags,&pose),"map track");
    };
    int global=0,local=0;
    for(const int i:{0,1,2,4,5,3,0}) {
        const auto &row=j.at("bigmap_cases").at(i);
        const std::string name=row.at("name");
        const Pixels px(dir,name);
        gt_bigmap_pose po{};
        const auto start=std::chrono::steady_clock::now();
        // Simulate an abrupt new map sample at measured-frame cadence. Use
        // the C ABI exactly as on a cut/recovery; this doesn't run HWND UI.
        if(stamp>1.) probe(px,GT_LOCAL_ONLY,po);
        if(po.status==GT_LOCAL) ++local;
        else {probe(px,GT_GLOBAL_ONLY,po);++global;}
        auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        const double err=std::hypot(po.x-double(row.at("cx")),po.y-double(row.at("cy")));
        auto scale=100*std::abs(po.scale/double(row.at("scale"))-1.);
        std::cout<<"cut "<<name<<" status="<<po.status<<" err="<<err<<" scale_pct="<<scale<<" ms="<<ms<<'\n';
        check((po.status==GT_LOCAL || po.status==GT_GLOBAL) && po.layer==0 && err<=6 && scale<1.5,"abrupt big map fixture");
        stamp+=.08;
    }
    unsigned negatives=0;
    for(const auto &row:j.at("bigmap_negatives")) {
        const Pixels px(dir,row.get<std::string>());
        gt_bigmap_pose local_po{},global_po{};
        probe(px,GT_LOCAL_ONLY,local_po);
        probe(px,GT_GLOBAL_ONLY,global_po);
        ++negatives;stamp+=.08;
        check(local_po.status==GT_LOST && global_po.status==GT_LOST,"3D negative including warm history");
    }
    {
        const auto &r=j.at("bigmap_cases").at(0);
        const Pixels px(dir,r.at("name").get<std::string>());
        gt_bigmap_pose relock{};
        probe(px,GT_LOCAL_ONLY,relock);
        check(relock.status==GT_LOCAL && relock.layer==0 &&
              std::hypot(relock.x-double(r.at("cx")),relock.y-double(r.at("cy")))<=6.,
              "warm registration returns after two unrelated samples");
    }
    std::cout<<"abrupt_cut_checks="<<(global+local)<<" local="<<local<<" global="<<global
             <<" 3D_negative_images="<<negatives<<" warm_and_cold_false_locks=0 warm_recovery_after_negatives=1\n";
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t **argv) try {
#else
int main(int argc,char **argv) try {
#endif
    check(argc==3,"usage: tg-r16-motion-replay fixture-dir full-atlas");
    std::cout<<std::fixed<<std::setprecision(4);
    seeds(fs::path(argv[1]),fs::path(argv[2]));
    world(fs::path(argv[1]),fs::path(argv[2]));
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
