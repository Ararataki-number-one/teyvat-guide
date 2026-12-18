#include "app/display_args.hpp"
#include "overlay/capture_visibility.hpp"
#include "overlay/hud_interaction.hpp"
#include "overlay/map_pin_art.hpp"
#include "storage/config.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace tg;
using A=HudActionKind;
void need(bool ok,const char *why) { if(!ok) throw std::runtime_error(why); }
void capture() {
    using B=Backend;
    constexpr std::array bs{B::wgc,B::automatic,B::dxgi,B::gdi};
    constexpr CaptureDiagnostic fresh{CaptureHealth::ok,CapturePhase::wgc_frame,0};
    for(B request:bs) for(bool allow:{false,true}) {
        const bool eligible=allow && (request==B::automatic || request==B::wgc);
        need(should_exclude_from_capture(request,allow)==!eligible,"abstract policy table");
        for(B observed:bs) for(B reported:bs) for(double age:{-1.,0.,1.5}) {
            const bool share=eligible && observed==B::wgc && reported==B::wgc && age>=0;
            for(long code:{0L,1L}) need(exclude_live_visual(request,observed,reported,age,
                    {fresh.health,fresh.phase,code},allow)==!share,"resolved WGC proof table");
            for(auto phase:{CapturePhase::none,CapturePhase::wgc_start,CapturePhase::affinity,CapturePhase::masked,
                            CapturePhase::geometry,CapturePhase::elevation,CapturePhase::dxgi_frame,CapturePhase::gdi_frame})
                need(exclude_live_visual(request,observed,reported,age,{fresh.health,phase,0},allow),"unverified phase");
            for(auto h:{CaptureHealth::denied,CaptureHealth::failed,CaptureHealth::elevated_fallback})
                need(exclude_live_visual(request,observed,reported,age,{h,fresh.phase,0},allow),"unverified health");
            need(exclude_live_visual(request,observed,reported,age,{fresh.health,fresh.phase,-1},allow),"invalid HRESULT");
        }
    }
    need(!safe_overlap(true,true,0,0x80020) && safe_overlap(true,true,0x11,0x80020) &&
         !safe_overlap(true,false,0x11,0x80020),"own visible HWND cannot be sampled by desktop capture");
}
void config(){
    namespace fs=std::filesystem;
    auto dir=fs::temp_directory_path()/("tg-r18-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    need(fs::create_directory(dir),"temp dir");
    struct Cleanup {fs::path d;~Cleanup(){std::error_code ec;fs::remove_all(d,ec);}} cleanup{dir};
    auto cfg=dir/"config.json";
    need(!load_config(cfg).allow_capture,"absent file must default private");
    std::ofstream(cfg)<<R"({"format_version":1,"sound_cue":false})";
    auto s=load_config(cfg);need(!s.allow_capture,"R17 config must default private");
    CapturePreference p{s.allow_capture};
    need(!p.enabled() && !p.consume(L"--allow-capture=on") && !p.consume(L"--allow-capture-on"),"strict switch");
    need(p.consume(L"--allow-capture") && p.enabled() && !p.saved,"session-only opt in");
    bool rejected=false;try {p.consume(L"--allow-capture");}catch(const std::invalid_argument&){rejected=true;}
    need(rejected,"duplicate CLI");
    // The real native store serializes only the tray choice.
    s.hud_scale=115;s.allow_capture=p.saved;save_config(cfg,s);
    need(!load_config(cfg).allow_capture,"unrelated save leaked CLI option");
    p.toggle();need(!p.enabled() && !p.saved,"tray can revoke session override");
    p.toggle();s.allow_capture=p.saved;save_config(cfg,s);auto on=load_config(cfg);
    need(on.allow_capture && !on.sound_cue && on.hud_scale==115,"saved true round trip");
    save_display_preferences(cfg,65,{},{});need(load_config(cfg).allow_capture,"foreign save lost choice");
    CapturePreference next{on.allow_capture};next.toggle();on.allow_capture=next.saved;save_config(cfg,on);
    need(!load_config(cfg).allow_capture,"saved false round trip");
    for(auto v:{"1","\"true\"","null"}) {
        std::ofstream(cfg)<<"{\"allow_capture\":"<<v<<"}";bool bad=false;
        try{(void)load_config(cfg);}catch(const std::exception&){bad=true;}
        need(bad,"non-boolean consent field accepted");
    }
}
bool inside(UiBox a,UiBox b){
    constexpr float e=.004f;
    return a.visible() && a.l>=b.l-e && a.r<=b.r+e && a.t>=b.t-e && a.b<=b.b+e;
}
void cards() {
    for(auto [w,h]:std::array<std::array<float,2>,4>{{{1280,720},{1920,1080},{2560,1440},{2560,1600}}})
      for(float dpi:{1.f,1.25f,1.5f,2.f}) for(bool collapsed:{false,true}) for(bool edit:{false,true}) {
        auto drawer=map_drawer(w,h,dpi,HudControls{},collapsed,edit,false);
        for(auto [x,y]:std::array<std::array<float,2>,5>{{{0,0},{w-1,0},{0,h-1},{w-1,h-1},{w/2,h/2}}})
          for(bool thumb:{false,true}) {
            const HudAction toggle{A::toggle_item_done,2,5},nav{A::jump_item,2,5};
            auto sc=spot_card_layout(x,y,w,h,drawer,thumb,toggle,nav,false);
            auto b=sc.box; auto m=spot_metrics(thumb);
            need(m.hint_h>=38 && m.hint_top+m.hint_h < m.divider() &&
                 m.divider()+10 <= m.cta_top() && m.cta_top()+m.cta_h+10 <= m.h,"two lines/divider/CTA spacing");
            need(inside(b,{8,drawer.safe_top,w-8,h-8}) && sc.s>0 &&
                 std::abs((b.b-b.t)/sc.s-(thumb?314:162))<.005f,"bounded 314/162 DIP card");
            need(!overlaps(b,drawer.panel) && !overlaps(b,drawer.pill) &&
                 !overlaps(b,{x-19,y-19,x+19,y+19}),"card covers anchor, drawer or status");
            need(sc.buttons[0].action.kind==A::card_close && sc.buttons[1].action==toggle &&
                 sc.buttons[2].action==nav,"CTA identity");
            for(size_t i=0;i<sc.buttons.size();++i) {
                const auto &c=sc.buttons[i];auto box=extent(c);
                need(inside(box,b) && hit_button(sc.buttons,c.x+c.w/2,c.y+c.h/2)==c.action,"CTA paint/hit mismatch");
                if(i)need(std::abs((b.b-box.b)/sc.s-10)<.004 && std::abs(c.h/sc.s-32)<.004,"CTA padding and height");
                for(size_t j=0;j<i;++j) need(!overlaps(box,extent(sc.buttons[j])),"CTA overlap");
            }
          }
      }
}
void halos(){
    using namespace hud;
    for(auto r:{PinRole::focus,PinRole::route,PinRole::other,PinRole::official,PinRole::teleport})
      for(bool hot:{false,true}) for(int state:{0,1,2}) for(float phase:{0.f,.5f,1.f})
        for(float dpi:{1.f,1.5f,2.f}) for(double zoom:{.8,1.,4.}) {
            auto ink=pin_ink(r,world_pin_radius(r,dpi,zoom),state,hot,phase);
            need(ink.ink_radius>=ink.r+(r==PinRole::focus?9.f:4.f),"shadow/halo damage margin");
            need(ink.ink_radius>=ink.shadow_far_r+2.2f && ink.ink_radius>=ink.shadow_near_r+1.4f,"offset shadow bounds");
            if(r==PinRole::focus) need(ink.outer_halo_r>ink.halo_r && ink.ink_radius>ink.outer_halo_r,"double focus rim coverage");
        }
}
}
int main() try {
    capture();config();cards();halos();
    std::cout<<"R18 policy and live backend gates; CLI/config isolation; 4 viewports x 4 DPIs x corner/center 314/162 cards; shadow/rim bounds passed\n";
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
