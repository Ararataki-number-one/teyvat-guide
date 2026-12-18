// Two independent real calibration crops; no seeds, fitted atlas offsets,
// generated replacements or fixture decisions in the tracking engine.
#include "tests/synthetic.hpp"
#include "capture/frame.hpp"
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
using Json=nlohmann::json;
struct Pixels {
    int w{},h{};
    std::vector<byte> rgb;
    explicit Pixels(const fs::path &file) {
        auto n=fs::file_size(file);
        check(n && n<=4*1024*1024,"unexpected PNG size");
        std::vector<byte> bytes(n);
        std::ifstream src(file,std::ios::binary);
        check(bool(src.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(n))),"read fixture");
        int raw{};
        std::unique_ptr<byte,decltype(&stbi_image_free)> data(
            stbi_load_from_memory(bytes.data(),int(n),&w,&h,&raw,3),stbi_image_free);
        check(data && w>0 && h>0 && w<=1024 && h<=1024,"bad live PNG");
        rgb.assign(data.get(),data.get()+w*h*3);
    }
    std::vector<byte> bgra() const {
        std::vector<byte> result(w*h*4,255);
        for(int i=0;i<w*h;++i)
            for(int c=0;c<3;++c) result[4*i+c]=rgb[3*i+2-c];
        return result;
    }
};
gt_pose track(gt_tracker *handle,const std::vector<byte> &data,int format,double time,int mode) {
    gt_pose p{};
    int stride=240*(format==GT_RGB8?3:4);
    check(data.size()==std::size_t(240*stride),"expected 240-square crop");
    check(!gt_track(handle,data.data(),240,240,stride,format,time,mode,&p),"gt_track");
    return p;
}
Handle fresh(const fs::path &map,double scale,double angle,bool search) {
    auto t=synth::open(map);
    check(!gt_configure(t.get(),scale,angle,-1) && !gt_set_scale_search(t.get(),search),"configure");
    return t;
}
void negative(const fs::path &map,const Pixels &im,double scale,bool search) {
    auto t=fresh(map,scale,0,search);
    auto p=track(t.get(),im.rgb,GT_RGB8,0,GT_GLOBAL_ONLY);
    check(p.status==GT_LOST && std::isnan(p.x) && std::isnan(p.y) && std::isnan(p.heading),
          "false lock in negative control");
}
void verify(const fs::path &map,const Pixels &im,const Json &row,bool full) {
    const auto &ref=row.at(full?"true_pos_full_map":"true_pos_in_patch");
    auto error=[&](const gt_pose &p){
        return std::hypot(p.x-ref.at(0).get<double>(),p.y-ref.at(1).get<double>());
    };
    auto bgra=im.bgra();
    const double scale=row.at("scale");
    gt_pose first{};
    for(int mode=0;mode<4;++mode) {
        const bool search=mode==2;
        const double initial=search?1.43:scale,angle=mode==3?NAN:0.;
        auto t=fresh(map,initial,angle,search);
        auto before=std::chrono::steady_clock::now();
        auto p=track(t.get(),mode?bgra:im.rgb,mode?GT_BGRA8:GT_RGB8,0,GT_GLOBAL_ONLY);
        auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-before).count();
        std::cout<<(full?"full":"patch")<<" id="<<row.at("id").get<std::string>()
                 <<" format="<<(mode?"BGRA":"RGB")<<" initial="<<initial<<" search="<<search
                 <<" auto_angle="<<(mode==3)<<" status="<<p.status
                 <<" xy="<<p.x<<','<<p.y<<" error_px="<<error(p)<<" ncc="<<p.score
                 <<" scale="<<p.scale<<" heading="<<p.heading<<" global_ms="<<elapsed<<'\n';
        check(p.status==GT_GLOBAL && p.layer==0 && error(p)<=3. && std::isfinite(p.heading) &&
              p.score>=.67 && (search || p.scale==scale),"live global result outside tolerance");
        if(mode==0) first=p;
        if(mode==1) check(std::hypot(p.x-first.x,p.y-first.y)<1e-5 &&
                          std::abs(p.score-first.score)<1e-5,"RGB/BGRA pose disagreement");
        auto local=track(t.get(),bgra,GT_BGRA8,.125,GT_LOCAL_ONLY);
        check(local.status==GT_LOCAL && error(local)<=3. && p.scale==local.scale,"live local handoff");
        if(mode==1 || mode==2) {
            // Windows feeds the asynchronously confirmed pose to another handle.
            auto worker=fresh(map,initial,angle,search);
            check(!gt_seed_pose(worker.get(),&p,0),"worker handoff");
            auto locked=track(worker.get(),bgra,GT_BGRA8,.125,GT_LOCAL_ONLY);
            check(locked.status==GT_LOCAL && error(locked)<=3.,"live worker local handoff");
        }
    }
    auto changed=im;
    for(int y=0;y<im.h;++y) for(int x=0;x<im.w/2;++x)
        for(int c=0;c<3;++c)
            std::swap(changed.rgb[3*(y*im.w+x)+c],changed.rgb[3*(y*im.w+im.w-1-x)+c]);
    negative(map,changed,scale,false);
    negative(map,changed,1.43,true);
    for(int level:{0,225,255}) {
        std::fill(changed.rgb.begin(),changed.rgb.end(),byte(level));
        negative(map,changed,scale,false);
    }
}
fs::path fixture(const fs::path &dir,const Json &entry) {
    const auto file=entry.at("file").get<std::string>();
    check(file.ends_with(".png") && file.find_first_of("/\\:")==std::string::npos,
          "fixture must be a local PNG basename");
    return dir/file;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t **argv) try {
#else
int main(int argc,char **argv) try {
#endif
    using namespace synth;
    check(argc==2 || argc==3,"usage: tg-r7-live FIXTURE_DIR [FULL_MAP]");
    const bool full=argc==3;
    fs::path dir=argv[1];
    std::ifstream file(dir/"real_live_r7_calibration.json");
    check(bool(file),"missing R7 calibration");
    const auto meta=Json::parse(file);
    const auto &display=meta.at("display"),&patch=meta.at("map_patch");
    auto box=tg::hud_layout(display.at("width"),display.at("height")).map;
    auto measured=display.at("measured_minimap_roi").get<std::array<int,4>>();
    check(std::abs(box.x-measured[0])<=1 && std::abs(box.y-measured[1])<=1 &&
          box.w==measured[2] && box.h==measured[3],"16:10 measured ROI");
    auto offset=patch.at("full_map_offset").get<std::array<int,2>>();
    const auto &samples=meta.at("samples");
    check(samples.is_array() && samples.size()>=2 &&
          samples.at(0).at("file")!=samples.at(1).at("file"),"need both independent fixtures");
    Scratch tmp;
    auto map=full?fs::path(argv[2]):tmp.dir/"live.gmap";
    auto wrong=tmp.dir/"wrong.gmap",duplicate=tmp.dir/"duplicate.gmap";
    if(!full) {
        Pixels png(fixture(dir,patch));
        check(png.w==1024 && png.h==1024,"invalid live patch");
        Plane atlas;atlas.init(png.w,png.h);
        for(int i=0;i<png.w*png.h;++i)
            atlas.data[i]=gt::luminance(png.rgb[3*i],png.rgb[3*i+1],png.rgb[3*i+2]);
        const double ppm=patch.at("pixels_per_meter");
        gt::build_map(map,1,ppm,[&](unsigned){return atlas;});
        gt::build_map(duplicate,2,ppm,[&](unsigned){return atlas;});
        // Real bottom-right terrain. Neither observed minimap is in this atlas.
        Plane other;other.init(384,384);
        for(int y=0;y<other.h;++y)
            std::copy_n(atlas.row(atlas.h-other.h+y)+atlas.w-other.w,other.w,other.row(y));
        gt::build_map(wrong,1,ppm,[&](unsigned){return other;});
    }
    std::cout<<std::fixed<<std::setprecision(6);
    for(const auto &row:samples) {
        auto a=row.at("true_pos_in_patch").get<std::array<double,2>>();
        auto b=row.at("true_pos_full_map").get<std::array<double,2>>();
        check(std::hypot(a[0]+offset[0]-b[0],a[1]+offset[1]-b[1])<1e-6 &&
              row.at("scale")==display.at("peak_scale"),"inconsistent calibration metadata");
        Pixels im(fixture(dir,row));
        check(im.w==240 && im.h==240,"live frame must be 240x240");
        verify(map,im,row,full);
        if(!full) for(const auto &path:{wrong,duplicate}) {
            negative(path,im,row.at("scale"),false);
            negative(path,im,1.43,true);
        }
    }
    std::cout<<(full?"full":"patch")<<" mirrored and flat images"
             <<(full?"":", wrong map and duplicate layers")<<": all GT_LOST\n";
    return 0;
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
