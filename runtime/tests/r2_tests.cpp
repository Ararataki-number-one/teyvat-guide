#include "app/navigation.hpp"
#include "app/pipeline_policy.hpp"
#include "capture/recovery.hpp"
#include "overlay/theme.hpp"
#include <iostream>
#include <memory>

using namespace tg;
namespace {
void require(bool ok,const char *msg) {if(!ok) throw std::runtime_error(msg);}
using RGB=std::array<Byte,3>;
constexpr RGB white{237,237,237},dark{45,45,45},gold{225,163,45},ice{75,181,221},
              violet{171,97,225},pink{225,103,150};
void point(Byte *p,RGB rgb) {p[0]=rgb[2];p[1]=rgb[1];p[2]=rgb[0];p[3]=255;}
void key(CaptureFrame &f,RGB icon) {
    for(int x=0;x<20;++x) for(int y=0;y<20;++y) {
        point(f.prompt.at(x+13,y+18),white);
        point(f.prompt.at(x+38,y+18),icon);
    }
    for(int x:{6,10}) for(int y:{6,10,14})
        if(x==6 || y<14) point(f.prompt.at(x+13,y+18),dark);
}
void row(CaptureFrame &f,RGB color,int top=100,int end=160) {
    for(int y=top;y<top+25;++y) {
        for(int x=0;x<245;++x) point(f.loot.at(x,y),{124,126,129});
        for(int x=12;x<40;++x) point(f.loot.at(x,y),color);
        for(int x=91;x<end;++x) if(x%8<3 || y==top+11) point(f.loot.at(x,y),{177,181,181});
    }
}
void snow(CaptureFrame &f,int x,int y) {
    f.map.bgra.fill(227);
    if(x<0) return;
    for(int j=-5;j<=5;++j) for(int i=-5;i<=5;++i) if(std::min(std::abs(i),std::abs(j))<=1)
        point(f.map.at(x+i,y+j),(i && j)?dark:white);
}
void events() {
    auto fp=std::make_unique<CaptureFrame>();auto &f=*fp;
    f.aux_fresh=true;f.aux_target=3;
    struct Example {Kind kind;RGB glyph,reward;};
    for(auto e:{Example{Kind::wingdrop,violet,violet},Example{Kind::wingdrop,ice,ice},
                Example{Kind::button,white,pink},Example{Kind::blueprint,white,ice},
                Example{Kind::spincrystal,gold,gold},Example{Kind::mora,white,gold},
                Example{Kind::chest,gold,violet},Example{Kind::investigate,white,gold}}) {
        Detector detector;
        Target t{3,e.kind,4,76,85};
        f.prompt.bgra.fill(0);f.loot.bgra.fill(0);f.map.bgra.fill(223);
        key(f,e.glyph);
        f.time=0;require(detector.observe(t,f)<0,"early glyph");
        f.time=.125;require(detector.observe(t,f)<0,"steady glyph");
        f.prompt.bgra.fill(0);row(f,e.reward);
        f.time=.25;require(detector.observe(t,f)==3,"mixed reward palette");
        f.time=.375;require(detector.observe(t,f)<0,"duplicate reward");
    }
    for(int scenario=0;scenario<9;++scenario) {
        Detector detector;
        Target eye{3,Kind::oculus,6,76,85};
        f.loot.bgra.fill(0);f.time=0;
        snow(f,scenario==1?98:76,85);
        if(scenario==2 || scenario==3 || scenario==4 || scenario==5) row(f,ice,40);
        require(detector.observe(eye,f)<0,"early star");
        f.time=.125;require(detector.observe(eye,f)<0,"steady star");
        snow(f,-1,0);f.loot.bgra.fill(0);
        if(scenario==2) {
            f.time=.25;require(detector.observe(eye,f)<0,"blank loot");
        }
        if(scenario==3) {row(f,ice,125);row(f,ice,18,220);} // old above retained newest
        else if(scenario==4) {row(f,ice,40);row(f,ice,125);} // second identical, newly appended
        else if(scenario==5) row(f,ice,118); // pure scroll
        else row(f,scenario==6?violet:ice);
        if(scenario==7) eye.map_x=NAN;
        if(scenario==8) ++f.gate;
        f.time=.375;
        require(detector.observe(eye,f)==((scenario==0 || scenario==4)?3:-1),"star, projection or temporal gate");
    }
    require(!Target{2,Kind::other,1}.valid(),"manual-only kind");
    require(kind_of("not_a_target")==Kind::unknown,"unknown type");
}
void display() {
    auto test=[](int w,int h,Rect map,Rect prompt,Rect loot) {
        auto layout=hud_layout(w,h);
        require(layout==Layout{map,prompt,loot},"aspect ratio formula");
        for(auto r:{layout.map,layout.prompt,layout.loot}) require(r.fits(w,h),"ROI outside physical client");
    };
    test(1920,1080,{63,20,210,210},{1120,498,300,120},{55,440,300,200});
    test(1920,1200,{63,80,210,210},{1120,558,300,120},{55,500,300,200});
    test(2560,1440,{84,27,280,280},{1493,664,400,160},{73,587,400,267});
    test(2560,1600,{84,107,280,280},{1493,744,400,160},{73,667,400,267});
    require(hud_layout(2560,1600,{{83,107,280,280},{},{}}).map==Rect{83,107,280,280},
            "manual tall-client minimap calibration lost");
    test(3440,1440,{84,27,280,280},{1933,664,400,160},{73,587,400,267});
    test(5120,1440,{84,27,280,280},{2773,664,400,160},{73,587,400,267});
    test(3840,2160,{126,40,420,420},{2240,996,600,240},{110,880,600,400});
    for(auto backend:{Backend::wgc,Backend::dxgi,Backend::gdi}) {
        for(auto pref:{Backend::automatic,backend})
            require(recovery(pref,backend,true,true,1).result==CaptureResult::denied,"denial fell back");
        require(recovery(backend,backend,false,true,1).retry==backend,"reacquire same backend");
        require(recovery(backend,backend,false,true,2).result==CaptureResult::failed,"forced backend fallback");
    }
    require(recovery(Backend::automatic,Backend::wgc,false,true,2).result==CaptureResult::failed &&
            recovery(Backend::automatic,Backend::dxgi,false,true,2).result==CaptureResult::failed &&
            recovery(Backend::automatic,Backend::gdi,false,false,0).result==CaptureResult::failed,
            "a generic failure or loss must not authorize a desktop backend");
    for(int mask=0;mask<16;++mask)
        require(elevated_fallback_allowed(mask&1,mask&2,mask&4,mask&8)==(mask==15),
                "fallback without all of affinity, elevation, privilege code and visibility");
    auto crop=bigmap_crop(2561,1601);
    require(crop.w==960 && crop.h==960 && crop.x==800 && crop.y==320,
            "60 percent centered crop not geometry-consistent");
}
void seed_wake() {
    // Idle capture has not changed game generation. A worker that needed
    // 1.05s still wakes a new frame for the verifier, never an old overlay.
    SeedGate slow{19,19,8.,9.05,9.05,-1.,true};
    require(slow.candidate() && !slow.display(),"slow valid worker result livelocked or was rendered stale");
    require(!should_wake_capture(false,19,19,7,7) &&
            should_wake_capture(false,19,19,8,7),"new seed cannot interrupt idle timer");
    slow.latest=9.14;slow.now=9.16;
    require(slow.candidate(),"stale result was not admitted to a new matching frame");
    slow.scene_matches=false;
    require(!slow.candidate(),"cut reused a delayed location");
    slow.scene_matches=true;slow.current=20;
    require(!slow.candidate(),"capture generation crossed");
    slow.current=19;slow.newer_proof=8.6;
    require(!slow.candidate(),"newer measured location was overwritten");
    slow.newer_proof=-1;slow.now=12.451;
    require(!slow.candidate(),"candidate exceeded bounded lifetime");
    slow.now=8.15;slow.latest=8.13;
    require(slow.display(),"fresh measured global result not publishable");
    slow.latest=7.98;
    require(!slow.candidate(),"frame from before seed admitted");
}
void feedback() {
    for(auto theme:{Theme::itto,Theme::minimal}) {
        auto text=toast(theme,{Cue::marked,22},3,14);
        require(text.find(L"剩 14 个")!=text.npos && text.find(L"P03")!=text.npos &&
                text.find(L"#22")!=text.npos && text.find(L"Alt+Z")!=text.npos &&
                text.find(L"−1")!=text.npos,"toast source or count");
        require(toast(theme,{Cue::skipped,4},3,14).find(L"−1")==text.npos,"skip did not decrement");
    }
}
}
int main() try {
    display();seed_wake();feedback();events();
    std::cout<<"R2 runtime: 5 layouts, fail-closed recovery, projected snow stars, stale-row veto, "
                "mixed rewards, manual-only other and origin-aware toast passed\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}

