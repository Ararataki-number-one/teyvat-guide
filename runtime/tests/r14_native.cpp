#include "capture/frame.hpp"
#include "capture/recovery.hpp"
#include "overlay/hud_interaction.hpp"
#include "overlay/hud_model.hpp"
#include <iostream>
#include <stdexcept>
using namespace tg;
namespace {
void require(bool b,const char* msg) {if(!b) throw std::logic_error(msg);}
void crops() {
    for(auto [w,h,box]:std::array<std::tuple<int,int,Rect>,5>{{
            {1920,1080,{63,20,210,210}},{2560,1440,{84,27,280,280}},
            {2560,1600,{84,107,280,280}},{3840,2160,{126,40,420,420}},
            {3440,1440,{84,27,280,280}}}})
        require(hud_layout(w,h).map==box,"unified ROI");
    Layout manual;manual.map={100,37,244,244};require(hud_layout(1920,1080,manual).map==manual.map,"override");
}
void capture_policy() {
    static_assert(!is_clickthrough_hud_overlay(0x80000) && !is_clickthrough_hud_overlay(0x20));
    static_assert(is_clickthrough_hud_overlay(0x80020));
    for(auto affinity:{0UL,1UL,0x11UL}) for(bool known:{false,true}) {
        require(safe_overlap(false,known,affinity,0x80020)==(known && affinity==0),"third-party affinity guard");
        require(safe_overlap(true,known,affinity,0x80000)==(known && affinity==0x11),"own exclusion guard");
    }
    require(initial_backend(Backend::automatic)==Backend::wgc && initial_backend(Backend::dxgi)==Backend::dxgi &&
            initial_backend(Backend::gdi)==Backend::gdi && initial_backend(Backend::wgc)==Backend::wgc,"initial backend");
    require(hard_latch(CapturePhase::masked) && hard_latch(CapturePhase::affinity) &&
            !hard_latch(CapturePhase::geometry) && !hard_latch(CapturePhase::elevation),"hard latch");
    require(wait_without_rebuild(true,1000) && wait_without_rebuild(false,40) && !wait_without_rebuild(false,41),"WGC static vs startup");
    require(valid_capture_origin(1936,1118,1935,1117,8,30,1920,1080) &&
            !valid_capture_origin(1936,1118,1935,1117,20,30,1920,1080) &&
            !valid_capture_origin(1936,1118,1935,1117,-1,0,1920,1080),"texture offset bounds");
}
void input() {
    EditLatch s;
    require(s.update(true,true,false),"hold");s.toggle(true);
    require(s.update(true,false,false),"pinned after release");
    s.toggle(true);require(!s.update(true,true,false),"explicit unpin suppresses still-held alt");
    require(!s.update(true,false,false) && s.update(true,true,false),"new alt edge");
    s.toggle(true);require(!s.update(true,true,true) && !s.update(true,true,false),"Esc cancels");
    s.update(true,false,false);s.toggle(false);require(!s.update(false,true,false) && !s.update(true,true,false),"focus loss cancels");
    require(!release_grace(false,100,101) && release_grace(true,100,300) && !release_grace(true,100,301),"release only");
    require(pin_drift_ok(10,10,16,10) && !pin_drift_ok(10,10,16,11) && !pin_action(HudActionKind::cycle_filter),"pin motion");
    HudControls c;auto controls=nav_buttons(c);for(auto &b:controls)
        require(b.h>=34 && (!b.enabled || hit_button(controls,b.x+1,b.y+1)==b.action),"paint/hit");
    ButtonRect tail{0,670,260,34,{HudActionKind::accept_proposal}};
    auto clipped=clipped_button(tail,.5f,.5f,-5,40,134,345,1280,720);
    require(clipped.visible() && clipped.l==0 && clipped.t==375 && clipped.b==385,"clip to parent and client");
    tail.y=691;require(!clipped_button(tail,.5f,.5f,2,40,134,345,1280,720).visible(),"no invisible CTA");
    for(auto &b:strip_buttons(c)) require(b.h>=34 && b.x>=0 && b.x+b.w<=704,"strip fit");
    require(strip_buttons(c).at(7).action.kind==HudActionKind::pin_controls &&
            strip_buttons(c).at(8).label==L"自动校准","top actions without fix");
    require(controls[controls.size()-2].action.kind==HudActionKind::pin_controls &&
            controls.back().action.kind==HudActionKind::calibrate_roi,"diagnosis without fix");
    for(auto [w,h]:std::array<std::pair<int,int>,3>{{{1280,720},{1920,1080},{2560,1600}}})
      for(float dpi:{1.f,1.5f,2.f}) for(auto desired:{426,458,690}) {
        auto map=hud_layout(w,h).map;auto bar=hud::strip_box(w,h,dpi,map);
        auto side=hud::stack_box(w,h,dpi,map,bar,desired);
        require(side.h>0 && side.y+side.h<=h && std::abs(side.w/268.-side.h/double(desired))<.005,"stack scale");
      }
}
}
int main() try {crops();capture_policy();input();std::cout<<"R14 native pure contracts passed\n";}
catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
