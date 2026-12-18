// Synthetic window geometry, real supplied minimap pixels. This does not
// open a game or exercise WGC, DXGI, GDI, DWM or any Windows privilege boundary.
#include "tests/synthetic.hpp"
#include "capture/frame.hpp"
#include <cstdio>
#include <array>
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
using tg::Rect;
using Json=nlohmann::json;
constexpr int size=240;
struct Display {int w,h;Rect measured,legacy;};
constexpr Display windows[]{
    {1920,1080,{63,20,210,210},{48,30,240,240}},
    {2560,1440,{84,27,280,280},{64,40,320,320}},
    {2560,1600,{84,107,280,280},{84,107,280,280}},
    {3440,1440,{84,27,280,280},{64,40,320,320}},
    {3840,2160,{126,40,420,420},{96,60,480,480}},
};
std::vector<byte> image(const fs::path& p){
    const auto len=fs::file_size(p);
    check(len>0 && len<=4*1024*1024,"unexpected PNG size");
    std::vector<byte> buf(len);
    std::ifstream f(p,std::ios::binary);
    check(bool(f.read(reinterpret_cast<char*>(buf.data()),std::streamsize(len))),"read PNG");
    int w,h,channels;
    std::unique_ptr<byte,decltype(&stbi_image_free)> data(
        stbi_load_from_memory(buf.data(),int(buf.size()),&w,&h,&channels,3),stbi_image_free);
    check(data && w==size && h==size,"need original square minimap crop");
    return {data.get(),data.get()+w*h*3};
}
// Source buffer is an implicit stylized scene: fixed neutral gray outside
// the independently specified HUD patch and the supplied PNG inside. At
// native box sizes >=240, expand sample cells so cropping the right rectangle
// preserves the original fixture bytes. This isolates crop geometry (not
// new interpolation accuracy). Sizes below 240 downsample by nearest.
// Normalize using the actual native SDR rule floor(i*sourceSpan/240).
std::vector<byte> crop(const std::vector<byte> &im,Rect placed,Rect clipped){
    std::vector<byte> bgra(size*size*4,255);
    for(int y=0;y<size;++y) for(int x=0;x<size;++x){
        int xx=clipped.x+x*clipped.w/size-placed.x;
        int yy=clipped.y+y*clipped.h/size-placed.y;
        auto *out=bgra.data()+4*(size*y+x);
        if(xx<0 || yy<0 || xx>=placed.w || yy>=placed.h){out[0]=out[1]=out[2]=80;continue;}
        auto source=[&](int u,int span){
            const int bias=span>=size?span-1:size/2;
            return std::clamp((u*size+bias)/span,0,size-1);
        };
        int ix=source(xx,placed.w),iy=source(yy,placed.h);
        auto *rgb=im.data()+3*(size*iy+ix);
        out[0]=rgb[2];out[1]=rgb[1];out[2]=rgb[0];
    }
    return bgra;
}
gt_pose cold(const fs::path &map,const std::vector<byte> &roi,double scale){
    auto t=synth::open(map);
    check(!gt_configure(t.get(),scale,0,-1),"configure");
    gt_pose out{};
    check(!gt_track(t.get(),roi.data(),size,size,4*size,GT_BGRA8,0,GT_GLOBAL_ONLY,&out),"track");
    return out;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t **argv) try {
#else
int main(int argc,char **argv) try {
#endif
    using namespace synth;
    check(argc==3,"usage: tg-r14-roi-replay R7_FIXTURES FULL_MAP");
    const fs::path dir=argv[1],map=argv[2];
    auto j=Json::parse(std::ifstream(dir/"real_live_r7_calibration.json"));
    std::cout<<std::fixed<<std::setprecision(3);
    for(const auto &k:j.at("samples")){
        auto file=k.at("file").get<std::string>();
        check(file.ends_with(".png") && file.find_first_of("/\\:")==file.npos,"fixture basename only");
        auto pixels=image(dir/file);
        const auto ref=k.at("true_pos_full_map").get<std::array<double,2>>();
        for(const auto &d:windows){
            const auto roi=tg::hud_layout(d.w,d.h).map;
            check(roi==d.measured,"R14 compositor fixture ROI coordinate mismatch");
            const auto p=cold(map,crop(pixels,d.measured,roi),k.at("scale"));
            const double err=std::hypot(p.x-ref[0],p.y-ref[1]);
            check(p.status==GT_GLOBAL && err<=3.,"corrected simulated window crop did not cold lock");
            auto q=d.legacy==d.measured?p:cold(map,crop(pixels,d.measured,d.legacy),k.at("scale"));
            check(d.legacy==d.measured || q.status!=GT_GLOBAL ||
                  std::hypot(q.x-ref[0],q.y-ref[1])>3.,"legacy crop matched independently placed HUD");
            std::cout<<d.w<<'x'<<d.h<<" "<<file<<" roi="<<roi.x<<','<<roi.y<<','<<roi.w<<','<<roi.h
                     <<" corrected="<<p.status<<" ncc="<<p.score<<" error_px="<<err
                     <<" legacy="<<q.status<<" legacy_error_px="<<std::hypot(q.x-ref[0],q.y-ref[1])<<'\n';
        }
    }
    return 0;
} catch(const std::exception &e) {
    std::cerr<<"R14 simulated window replay: "<<e.what()<<'\n';
    return 1;
}
