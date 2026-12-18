#include "overlay/hud_interaction.hpp"
#include "overlay/map_pin_art.hpp"
#include <iterator>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace tg;
using A=HudActionKind;
namespace {
void require(bool ok,const char *msg) {if(!ok)throw std::logic_error(msg);}
bool inside(UiBox child,UiBox parent) {
    constexpr float eps=.005f;
    return child.visible() && child.l>=parent.l-eps && child.t>=parent.t-eps &&
           child.r<=parent.r+eps && child.b<=parent.b+eps;
}
void test_pngs(const std::filesystem::path &base) {
    constexpr std::array<unsigned char,26> header{137,80,78,71,13,10,26,10,0,0,0,13,'I','H','D','R',
        0,0,0,64,0,0,0,64,8,6};
    for(auto name:{"chest","oculus","investigate","wingdrop","button","blueprint","mora","spincrystal","teleport"}) {
        std::ifstream in(base/(std::string("pin_")+name+".png"),std::ios::binary);
        std::vector<unsigned char> png((std::istreambuf_iterator<char>(in)),{});
        require(tg::hud::map_icon_png(png),"production icon gate");in.clear();in.seekg(0);std::array<unsigned char,26> bytes{};
        require(bool(in.read(reinterpret_cast<char*>(bytes.data()),bytes.size())) && bytes==header,"expected 64x64 RGBA PNG IHDR");
    }
}
void check_drawer(float w,float h,float dpi,bool collapsed,bool edit,bool free) {
    HudControls c;c.free=free;c.can_mark=true;c.can_nearest=true;c.filter=MarkerFilter::mora;
    auto f=map_drawer(w,h,dpi,c,collapsed,edit,true);
    auto client=UiBox{0,0,w,h};
    require(f.open!=collapsed && inside(f.panel,client) && inside(f.pill,client) && !overlaps(f.pill,f.panel),"drawer/pill bounds");
    require(f.pill.t==(h==1600?54.f:14.f),"Legion top strip");
    require(f.buttons.size()==(collapsed?1u:(edit?17u:15u)),"exact drawer controls");
    int nearest=0,end=0,icons=0,primary=0,filters=0;
    for(size_t i=0;i<f.buttons.size();++i) {
        const auto &b=f.buttons[i];auto box=extent(b);require(inside(box,f.panel),"drawer control outside painted frame");
        for(size_t j=0;j<i;++j)require(!overlaps(box,extent(f.buttons[j])),"drawer controls overlap");
        require(hit_button(f.buttons,b.x+b.w*.5f,b.y+b.h*.5f)==(b.enabled?b.action:HudAction{}),"draw-hit discrepancy");
        icons+=b.show_icon;primary+=b.primary;nearest+=b.action.kind==A::nearest;end+=b.action.kind==A::end_free;
        if(b.action.kind==A::set_filter) {
            ++filters;
            require((b.action.filter==MarkerFilter::mora)==b.active,"invalid active filter");
            if(b.show_icon) {
                const auto idx=int(b.action.filter)-2;
                constexpr std::array<Kind,4> kinds{Kind::chest,Kind::oculus,Kind::wingdrop,Kind::mora};
                require(idx>=0 && idx<4 && b.icon_kind==kinds[idx],"wrong illustrated kind");
            }
        }
    }
    if(!collapsed)require(icons==4 && primary==1 && filters==6 && nearest==!free && end==free,"drawer semantics or nav cancel");
    for(auto pos:std::array<std::array<float,2>,5>{{{0,0},{w-1,0},{0,h-1},{w-1,h-1},{w*.5f,h*.5f}}}) {
        for(bool thumb:{false,true}) {
            HudAction toggle{A::toggle_item_done,6,120};HudAction nav{A::jump_item,6,120};
            auto sc=spot_card_layout(pos[0],pos[1],w,h,f,thumb,toggle,nav,true);
            require(inside(sc.box,{8,f.safe_top,w-8,h-8}) && !overlaps(sc.box,f.panel) && !overlaps(sc.box,f.pill),"spot card not bounded");
            require(!overlaps(sc.box,{pos[0]-19,pos[1]-19,pos[0]+19,pos[1]+19}),"card covers anchor");
            require(sc.buttons[0].action.kind==A::card_close && sc.buttons[1].action==toggle && sc.buttons[2].action==nav,"incorrect CTA identity");
            for(size_t i=0;i<sc.buttons.size();++i){auto &b=sc.buttons[i];require(inside(extent(b),sc.box),"CTA outside card");
                require(hit_button(sc.buttons,b.x+b.w/2,b.y+b.h/2)==b.action,"card paint/hit mismatch");
                for(size_t j=0;j<i;++j)require(!overlaps(extent(b),extent(sc.buttons[j])),"CTA overlap");
            }
        }
    }
}
}
int main(int argc,char **argv) try {
    require(argc==2,"missing icons directory");test_pngs(argv[1]);
    require(pin_intent(PinPress::left)==PinIntent::inspect && pin_intent(PinPress::right)==PinIntent::toggle &&
        pin_intent(PinPress::middle)==PinIntent::navigate && pin_intent(PinPress::alt_left)==PinIntent::navigate &&
        pin_intent(PinPress::hover)==PinIntent::hover && pin_gesture(PinPress::left)==PinGesture::ignore,"pin gesture regression");
    SelectedPin p{1,4,0,{},100,200};
    require(p.stays(122,200,0) && !p.stays(122.01f,200,0) && !p.stays(116,216,0) && !p.stays(100,200,1),"anchor drift/layer");
    require(pin_drift_ok(0,0,6,0) && !pin_drift_ok(0,0,5,4),"mutation drift separate from display");
    require(pin_hit_radius(.8f)==11 && pin_hit_radius(1.25f)==14 && pin_hit_radius(2)==18,"DPI hit radius");
    for(int r:{11,14,18})for(float cx:{50.f,50.25f})for(float cy:{50.f,50.75f}) {
        std::vector<RenderedRoutePin> pts{{cx,cy,0,4}};
        for(int y=30;y<71;++y)for(int x=30;x<71;++x){auto [l,end]=pin_disk_row(cx,cy,y,r);
            require((x>=l && x<end)==(hit_route_pin(pts,x,y,false,r).kind!=A::none),"disk region vs hit predicate");}
    }
    auto official=spot_card_layout(640,360,1280,720,1,false,-1,-1,"9527",0,false);
    require(official.buttons[1].action.official_id=="9527" && !official.buttons[2].enabled &&
        official.buttons[1].action.kind==A::toggle_official_pin_done && official.buttons[2].action.kind==A::nav_official,"official card authority");
    for(auto [w,h]:std::array<std::array<float,2>,4>{{{1280,720},{1920,1080},{2560,1440},{2560,1600}}})
        for(float dpi:{1.f,1.25f,1.5f,2.f}) for(bool col:{false,true})for(bool edit:{false,true})for(bool free:{false,true})
            check_drawer(w,h,dpi,col,edit,free);
    std::cout<<"R17: nine RGBA headers; 4 viewports x 4 DPIs; drawer, card, real anchor and legacy gestures passed\n";
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
