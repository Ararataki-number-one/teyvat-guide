// Offline content smoke. Reads the exact BMP pixels Windows' DemoWindow
// draws. No HWND, no GPU, no claims about platform capture or rendering.
#include "app/series_navigation.hpp"
#include "overlay/theme.hpp"
#include "storage/config.hpp"
#include "zip_fixture.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>
using namespace tg;
namespace {
using Bytes=std::vector<std::uint8_t>;
std::uint32_t word(const Bytes &b,int n) {
    return std::uint32_t(b[n])|(std::uint32_t(b[n+1])<<8)|(std::uint32_t(b[n+2])<<16)|(std::uint32_t(b[n+3])<<24);
}
Bytes read_bmp(const fs::path &path) {
    auto size=fs::file_size(path);
    ensure(size>=54 && size<=2*1024*1024,"bad BMP size");
    Bytes image(static_cast<std::size_t>(size));
    std::ifstream in(path,std::ios::binary);
    ensure(bool(in.read(reinterpret_cast<char*>(image.data()),std::streamsize(size))),"bad BMP");
    ensure(image[0]=='B' && image[1]=='M' && word(image,18)==640 && word(image,22)==448 &&
           word(image,26)==(24u<<16|1) && word(image,30)==0 &&
           word(image,10)<=size-std::min<std::uintmax_t>(size,640u*448*3) && word(image,10)>=54,
           "expected 640x448 RGB24 bitmap");
    return image;
}
void crop(const Bytes &bmp,int x,int y,Buffer<240,240> &frame) {
    ensure(x>=120 && x<=520 && y>=120 && y<=328,"demo center outside padded area");
    for(int v=0;v<240;++v) for(int u=0;u<240;++u) {
        auto source=bmp.data()+word(bmp,10)+3*((447-(y-120+v))*640+(x-120+u));
        auto pixel=frame.at(u,v);
        std::copy_n(source,3,pixel);pixel[3]=255;
    }
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t **argv)
#else
int main(int argc,char **argv)
#endif
try {
    ensure(argc==2,"usage: tg-demo-probe <demo folder>");
    fs::path dir=argv[1];
    std::array<Bytes,2> atlas{read_bmp(dir/"world.bmp"),read_bmp(dir/"world-1.bmp")};
    auto map=dir/"series-demo.gmap";
    auto manifest=dir/"series.json";
    auto series=load_series(manifest);
    auto utf=map.u8string();
    using Tracker=std::unique_ptr<gt_tracker,decltype(&gt_close)>;
    auto open=[&] {
        Tracker t(gt_open(reinterpret_cast<const char *>(utf.c_str())),gt_close);
        ensure(t && !gt_configure(t.get(),1,0,-1),"cannot configure demo tracker");
        return t;
    };
    auto global=open(),local=open();
    gt_map_info info{};
    ensure(!gt_info(local.get(),&info) && info.layers==2 && info.width==640 && info.height==448,
           "unexpected map geometry");
    series.verify(map,info);
    ensure(series.parts.size()==3,"expected demo 3P");
    Temp tmp;
    auto state=tmp.dir/fs::path(u8"演示 进度");
    fs::create_directories(state);
    auto db=state/"demo-progress.sqlite",cfg=state/fs::path(u8"启动 配置.json");
    auto backup=state/fs::path(u8"我的 备份.json");
    auto real=state/"progress.sqlite";
    atomic_write(real,"do not modify");
    save_config(cfg,{manifest,map,{{34,228,240,240},{},{}},false,AutoMarkMode::off});
    auto prefs=load_config(cfg);
    ensure(fs::equivalent(prefs.route,manifest) && fs::equivalent(prefs.map,map) &&
           prefs.boxes.map==Rect{34,228,240,240},"UTF-8 config roundtrip");
    auto mm=std::make_unique<Buffer<240,240>>();
    int count=0;double worst=0;
    {
        SeriesNavigation nav(series,db);
        for(int p=0;p<3;++p) {
            ensure(nav.current()==p && nav.navigation().remaining()==2,"demo F7 order");
            for(int i=0;i<2;++i) {
                auto &item=nav.route().points.at(i);
                ensure(item.layer==i && nav.navigation().index()==i,"demo current item");
                int x=int(std::lround(item.x)),y=int(std::lround(item.y));
                double now=10+p*5+i*2;
                crop(atlas.at(i),x,y,*mm);
                gt_pose initial{};
                ensure(!gt_track(global.get(),mm->bgra.data(),240,240,960,GT_BGRA8,now,
                    GT_GLOBAL_ONLY,&initial) && initial.status==GT_GLOBAL && initial.layer==i,
                    "global demo recovery failed");
                ensure(!gt_seed_pose(local.get(),&initial,now),"global->local seed");
                for(int dx:{0,5,10,5,0}) {
                    crop(atlas.at(i),x+dx,y,*mm);
                    gt_pose measured{};
                    now+=.125;
                    ensure(!gt_track(local.get(),mm->bgra.data(),240,240,960,GT_BGRA8,now,
                        GT_LOCAL_ONLY,&measured) && measured.status==GT_LOCAL && measured.layer==i,
                        "local demo tracking failed");
                    double error=std::hypot(measured.x-x-dx,measured.y-y);
                    worst=std::max(worst,error);
                    ensure(error<1.25,"incorrect demo position");
                    ++count;
                }
                std::cout<<"P"<<p+1<<" L"<<i<<" center "<<x<<','<<y<<" acquired score="<<initial.score<<"\n";
                ensure(nav.mark(2,now) && nav.undo(now+3.99) && nav.navigation().index()==i,
                       "skip+undo");
                ensure(nav.mark(1,now+4.1) && nav.navigation().remaining()==1-i,"manual mark");
            }
            ensure(completion_rate(nav.navigation())==100,"F8 rate");
            if(p<2) ensure(nav.select(nav.next_unfinished()),"F7 cycle");
        }
        ensure(nav.backup(backup)==3,"demo content backup");
    }
    SeriesNavigation restored(series,state/fs::path(u8"本地 恢复.db"));
    ensure(restored.restore(backup).applied()==6 && restored.next_unfinished()==-1,"UTF-8 backup restore");
    std::ifstream live(real);std::string marker;std::getline(live,marker);
    ensure(marker=="do not modify","isolated progress");
    std::cout<<"Demo content only: 6 global, "<<count<<" local; worst local error "<<worst
             <<" px. All three parts, skip/undo/mark, UTF-8 & spaced paths passed. No Windows GUI test.\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
