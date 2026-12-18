#include "overlay/hud_interaction.hpp"
#include <iostream>
#include <stdexcept>
using namespace tg;
using A=HudActionKind;
static void check(bool b,const char *s) {if(!b) throw std::logic_error(s);}
int main() try {
    std::vector<RenderedRoutePin> p{{6,0,3,1},{0,0,-1,-1,"12345",Kind::chest,1}};
    check(hit_route_pin(p,0,0,false).kind==A::toggle_item_done,"route should win within six physical pixels");
    check(hit_route_pin(p,0,8,false).kind==A::toggle_item_done,"priority determined by centers, not cursor");
    check(hit_route_pin(p,-13,0,false).kind==A::toggle_official_pin_done,"priority never extends 14px radius");
    p[0].x=6.01f;
    check(hit_route_pin(p,0,0,false).official_id=="12345","nearest outside priority core");
    check(hit_route_pin(p,0,0,true).kind==A::nav_official,"visible completed pin can be deliberately targeted without altering completion");
    p[1].state=0;
    check(hit_route_pin(p,0,0,true)==HudAction{A::nav_official,-1,-1,MarkerFilter::all,"12345"},"right click targets rendered uncollected official only");
    p[0].x=-21;p[1].x=14;
    check(hit_route_pin(p,0,0,false).kind==A::toggle_official_pin_done,"official 14px inclusive");
    p[1].x=14.01f;check(hit_route_pin(p,0,0,false).kind==A::none,"outside radius");
    p.clear();check(hit_route_pin(p,0,0,false).kind==A::none,"no hit on hidden/aggregated/unrendered pins");
    check(proposal_action(false,-1,2).kind==A::none && proposal_action(true,3,-1).kind==A::none,"no candidate");
    check(proposal_action(false,3,2)==HudAction{A::accept_proposal,3},"nearby immutable part");
    check(proposal_action(true,3,2)==HudAction{A::accept_next_part,2},"cleared advances in order");
    check(proposal_action(false,4,2)!=proposal_action(false,3,2),"stale candidate rejected");
    struct Panel {int left,top,right,bottom;};
    std::vector<Panel> masks{{0,0,12,12}};
    p={{10,10,-1,-1,"7",Kind::oculus,0,3.8f,0},{22,15,-1,-1,"8",Kind::chest,0,3.8f,0},
       {23,15,1,2,{},Kind::chest,0,7,7},{58,19,-1,-1,"9",Kind::chest,0,3.8f,0}};
    drop_covered_pins(p,masks);
    check(p.size()==2 && p.front().part==1 && p.back().official_id=="9","invisible badge/overpaint halo remained");
    HudControls c;c.hide_completed=true;
    for(const auto &buttons:{nav_buttons(c),map_toolbar(1280,720,c)}) {
        int count=0;
        for(auto &b:buttons) if(b.action.kind==A::toggle_hide_completed) {
            ++count;check(b.active && hit_button(buttons,b.x+b.w/2,b.y+b.h/2)==b.action,"filter paint/hit");
        }
        check(count==1,"completion filter must appear once per toolbar");
    }
    c.free=c.can_nearest=true;c.navigation_mode=NavigationMode::gps;
    for(auto b:{strip_buttons(c),map_toolbar(1024,768,c),nav_buttons(c)}) {
        check(std::count_if(b.begin(),b.end(),[](auto &x){return x.action.kind==A::nearest && x.enabled;})==1,"nearest chip absent");
    }
    for(auto b:{map_toolbar(1024,768,c),nav_buttons(c)}) {
        auto i=std::find_if(b.begin(),b.end(),[](auto &x){return x.action.kind==A::end_free;});
        check(i!=b.end() && hit_button(b,i->x+1,i->y+1)==i->action,"end free chip absent or unclickable");
    }
    std::cout<<"R10 HUD mixed rendered hits, filter chips and explicit destinations passed\n";
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
