// Synthetic window geometry, real supplied minimap pixels. This does not
// open a game or exercise WGC, DXGI, GDI, DWM or any Windows privilege boundary.
#include "tests/synthetic.hpp"
#include "app/minimap_locator.hpp"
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
tg::Buffer<240,240> sample(const std::vector<byte> &im,Rect placed,Rect region){
    auto bytes=crop(im,placed,region);tg::Buffer<240,240> out;std::copy(bytes.begin(),bytes.end(),out.bgra.begin());return out;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t **argv) try {
#else
int main(int argc,char **argv) try {
#endif
    using namespace synth;
    check(argc==3,"usage: tg-r15-locator-replay FIXTURES MAP");
    const fs::path dir=argv[1],map=argv[2];
    auto j=Json::parse(std::ifstream(dir/"real_live_r7_calibration.json"));
    auto tracker=synth::open(map);
    for(const auto &k:j.at("samples")){
        auto file=k.at("file").get<std::string>();check(file.ends_with(".png") && file.find_first_of("/\\:")==file.npos,"fixture basename only");
        auto pixels=image(dir/file);const auto ref=k.at("true_pos_full_map").get<std::array<double,2>>();
        const int w=2560,h=1600;const Rect shifted{184,156,280,280}; // deliberately not the built-in ROI
        auto search=sample(pixels,shifted,tg::locator::scan_region(w,h));
        const auto candidates=tg::locator::candidates(search,w,h);
        check(!candidates.empty(),"no cyan components from offset captured minimap");
        check(!gt_configure(tracker.get(),double(k.at("scale")),0,-1),"configure");
        double score=0,err=0;Rect accepted{};int tried=0;
        for(auto r:candidates){
            ++tried;auto roi=sample(pixels,shifted,r);gt_pose pose{};gt_reset(tracker.get());
            check(!gt_track(tracker.get(),roi.bgra.data(),240,240,960,GT_BGRA8,tried,GT_GLOBAL_ONLY,&pose),"track");
            if(!tg::locator::verified(pose))continue;
            accepted=r;score=pose.score;err=std::hypot(pose.x-ref[0],pose.y-ref[1]);break;
        }
        check(accepted.w && std::abs(accepted.x-shifted.x)<=6 && std::abs(accepted.y-shifted.y)<=6 &&
              accepted.w==shifted.w && err<=12,"global verifier rejected offset fixture or wrong map lock");
        std::cout<<file<<" score="<<score<<" deltaX="<<accepted.x-shifted.x<<" deltaY="<<accepted.y-shifted.y<<" atlas_error_px="<<err<<" candidates_tested="<<tried<<"\n";
    }
    return 0;
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
