#include "overlay/hud_interaction.hpp"
#include "capture/sampled_regions.hpp"
#include "capture/recovery.hpp"
#include <stdexcept>
#include <iostream>
using namespace tg;
namespace {
void check(bool b,const char *s){if(!b) throw std::logic_error(s);}
void interaction() {
    using A=HudActionKind;using F=MarkerFilter;
    for(auto f=F::all;;) {
        check(parse_filter(filter_name(f))==f,"filter round trip");
        check(show_marker(f,Kind::other,2,5,2,5),"current target hidden");
        f=next_filter(f);if(f==F::all) break;
    }
    check(parse_filter("junk")==F::all,"unknown setting");
    check(!show_marker(F::current_part,Kind::mora,-1,-1,-1,-1),"unbound supplemental current");
    check(show_marker(F::chest,Kind::chest,-1,-1,0,0),"supplemental kind");
    check(!show_marker(F::chest,Kind::mora,0,2,0,1),"wrong kind leaked");
    HudControls c;c.filter=F::oculus;c.mode=AutoMarkMode::core;c.can_mark=c.can_next=true;
    auto buttons=[&](const auto &g) {
        for(const auto &b:g) check(hit_button(g,b.x+b.w/2,b.y+b.h/2)==(b.enabled?b.action:HudAction{}),"draw/hit disagreement");
    };
    for(auto g:{strip_buttons(c),nav_buttons(c),board_footer(c)}) buttons(g);
    auto strip=strip_buttons(c);
    const auto first_mark=std::find_if(strip.begin(),strip.end(),[](auto &b){return b.action.kind==A::mark;});
    check(first_mark!=strip.end() && first_mark->y==46 && first_mark->h>=34,"dock geometry");
    check(hit_button(strip,0,0).kind==A::none && hit_button(strip,96,50).kind==A::none,"transparent gap/dock half-open edge");
    for(auto [w,h]:{std::pair{320,180},std::pair{1920,1080},std::pair{2560,1600}}) {
        auto bar=map_toolbar(float(w),float(h),c);buttons(bar);check(bar.size()==11,"map chips include R10 completion filter");
        check(std::abs(bar.front().x-(w-bar.back().x-bar.back().w))<.01f,"toolbar not centered");
        for(int j=0;j<6;++j) {
            auto &b=bar[j];
            check(b.action.kind==A::set_filter && b.action.filter==F(j) && b.active==(F(j)==F::oculus),"filter state");
        }
    }
    c.part_next=true;auto pg=board_footer(c);buttons(pg);
    check(pg.back().action.part==0 && pg[1].action.part==-1,"paging columns alias");
    std::array<ButtonRect,2> row{board_part(1,2,3,true,true),board_part(0,2,5,false,false)};buttons(row);
    auto item=board_item(4,3,23,true,false);buttons(item);
    check(item[0].action==HudAction{A::jump_item,3,23} && item[1].action==HudAction{A::toggle_item_done,3,23},"row toggles via checkbox only");
    std::array<RenderedRoutePin,4> pins{{{14,0,2,3},{14,0,4,7},{0,0,-1,-1},{0,0,99,-1}}};
    check(hit_route_pin(pins,0,0,false)==HudAction{A::toggle_item_done,4,7},"nearest route/topmost tie/supplemental");
    check(hit_route_pin(pins,28,0,true)==HudAction{A::jump_item,4,7},"14px boundary/right jump");
    check(hit_route_pin(pins,28.01f,0,true).kind==A::none && hit_route_pin({},14,0,false).kind==A::none,"no phantom hit");
    pins[0].x=12;check(hit_route_pin(pins,0,0,false).part==2,"nearest physical route pin");
}
void geometry() {
    Layout l=hud_layout(2560,1600);
    int ox=-1792,oy=73;
    for(bool aux:{false,true}) for(bool probe:{false,true}) {
        SampledRegions regions(l,2560,1600,aux,probe);
        check(regions.valid && regions.count==1+2*aux+probe,"sample plan drift");
        check(!regions.touches(ox,oy,ox,oy,ox+2560,oy+42),"42px FPS band outside sample");
        auto hit=[&](Rect r) {return regions.touches(ox,oy,ox+r.x,oy+r.y,ox+r.x+1,oy+r.y+1);};
        check(hit(l.map),"sampled map omitted");check(hit(l.loot)==aux,"unsampled loot/covered loot");
        // Take rightmost bottom pixel of prompt: no overlap with central map crop.
        check(hit({l.prompt.x+l.prompt.w-1,l.prompt.y+l.prompt.h-1,1,1})==aux,"prompt mask");
        check(hit(bigmap_crop(2560,1600))==probe,"probe mask");
        check(!regions.touches(ox,oy,ox+l.map.x-3,oy+l.map.y,ox+l.map.x,oy+l.map.y+10),"touching edge not overlap");
        check(regions.touches(ox,oy,ox+l.map.x-3,oy+l.map.y,ox+l.map.x+1,oy+l.map.y+10),"one pixel clipped intersection");
    }
    check(SampledRegions(hud_layout(1920,1080),1920,1080,false,false).touches(0,0,0,0,1920,42),"short HUD's minimap DOES overlap same bar");
    l.prompt.x=-1;
    check(!SampledRegions(l,2560,1600,true,true).valid && SampledRegions(l,2560,1600,false,false).valid,"bad requested ROI fails closed");
    for(bool open:{false,true}) for(bool verified:{false,true}) for(bool mismatch:{false,true}) for(bool clear:{false,true})
        check(elevated_fallback_allowed(open,mismatch,verified,clear)==(open&&verified&&mismatch&&clear),"protection/unknown/elevation");
    for(auto b:{Backend::wgc,Backend::dxgi,Backend::gdi})
        check(recovery(Backend::automatic,b,true,true,1).result==CaptureResult::denied,"denial precedes retry");
}
}
int main() try {
    interaction();geometry();std::cout<<"R9 button/pin/filter and sampled-region contracts passed\n";
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
