#include "overlay/flagship_ux.hpp"
#include "overlay/hud_interaction.hpp"
#include "app/display_args.hpp"
#include "storage/config.hpp"
#include <chrono>
#include <iostream>
#include <limits>
using namespace tg;
using A=HudActionKind;
namespace {
void need(bool b,const char* why){if(!b)throw std::logic_error(why);}
void pure(){
    using namespace hud;
    need(clean_part_title(L"　巡猎者木屋 共19个(1-19)成就数18")==L"巡猎者木屋","CN metadata");
    need(clean_part_title(L"彩冰镇（2）　共9个")==L"彩冰镇" && clean_part_title(L"白桦雪藏地｜成就")==L"白桦雪藏地","CJK delimiters");
    need(clean_part_title(L"北岸 南坡 - 成就")==L"北岸 南坡" && clean_part_title(L"东-西 港")==L"东-西 港","internal punctuation");
    need(clean_part_title(L"春夏秋冬天地山川日月星辰").size()==10,"maximum title");
    constexpr auto bv="BV1BMgj6MEz4";auto url=bilibili_timestamp_url(bv,2,64.9);
    need(url=="https://www.bilibili.com/video/BV1BMgj6MEz4?p=2&t=64","canonical URL");
    need(!bilibili_timestamp_url(bv,1,0).empty() && !bilibili_timestamp_url(bv,256,86400).empty(),"valid boundaries");
    for(auto bad:{"BV1xx0000000","file://","BV1BMgj/MEz4","BV1BMgj?MEz4","AB1BMgj6MEz4","BV123"})need(bilibili_timestamp_url(bad,1,1).empty(),"invalid identifier");
    for(double bad:{-1.,86400.1,std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity()})need(bilibili_timestamp_url(bv,2,bad).empty(),"invalid timestamp");
    need(bilibili_timestamp_url(bv,0,1).empty() && bilibili_timestamp_url(bv,257,1).empty(),"invalid P");
    need(format_mmss(0)==L"00:00" && format_mmss(61)==L"01:01" && format_mmss(342)==L"05:42" && format_mmss(3665)==L"1:01:05" && format_mmss(86400)==L"24:00:00" && format_mmss(NAN).empty() && format_mmss(-1).empty() && format_mmss(86400.1).empty(),"display timestamp");
    std::array<MiniAnchor,2> picks{{{0,0},{50,0}}};
    for(double dpi:{1.,1.5,2.})need(!minimap_pin_spacing_ok(0,14*dpi-.01,picks,14*dpi) &&
        minimap_pin_spacing_ok(0,14*dpi,picks,14*dpi),"DPI spacing radius");
    std::array<Point,8> pts{};pts[3].realm=Realm::shadow_realm;pts[4].realm_index=2;pts[5].layer=1;
    need(sublayer_tag(pts[0])==0 && sublayer_tag(pts[3])==2 && sublayer_tag(pts[5])==1,"surface/shadow/underground");
    pts[3].layer=1;need(sublayer_tag(pts[3])==2,"shadow takes precedence");
    for(float r:{8.5f,14.f,22.f,27.28f})for(bool right:{false,true})for(int digits:{1,2,3,4}){
        auto g=corner_stamp(r,right,digits);need(g.dy<0 && (right?g.dx>0:g.dx<0) &&
            g.damage_radius()>=std::hypot(g.dx,g.dy)+g.r+1.f,"stamp inset and full antialiased ink");
    }
    std::array<int,7> pending{0,2,3,4,5,6,7};std::vector<std::pair<int,int>> edges;
    part_chain(pts,pending,{},[&](int a,int b){edges.emplace_back(a,b);});
    need(edges==std::vector<std::pair<int,int>>{{0,2},{6,7}},"pending order or cross-space chord");
}
void prefs(){
    namespace fs=std::filesystem;
    auto dir=fs::temp_directory_path()/("tg-r19-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    need(fs::create_directory(dir),"isolated temp");
    struct Clear {fs::path p;~Clear(){std::error_code ec;fs::remove_all(p,ec);}} clear{dir};
    const auto cfg=dir/"prefs.json";auto s=load_config(cfg);
    need(s.show_part_chain && !s.allow_capture,"legacy defaults");s.sound_cue=false;save_config(cfg,s);
    auto d=display_args(std::array<std::wstring_view,4>{L"--show-part-chain",L"off",L"--capture-visible",L"on"});
    save_display_preferences(cfg,d.opacity,d.scale,d.hide,d.chain,d.capture);
    s=load_config(cfg);need(!s.show_part_chain && s.allow_capture && !s.sound_cue,"independent saved toggles");
    save_display_preferences(cfg,{},85,{});s=load_config(cfg);need(!s.show_part_chain && s.allow_capture && s.hud_scale==85,"preserved across legacy saves");
    need(display_status_json(s).find("\"show_part_chain\":false")!=std::string::npos && display_status_json(s).find("\"allow_capture\":true")!=std::string::npos,"readback");
    CapturePreference sess{};need(sess.consume(L"--allow-capture") && !sess.saved,"session/saved isolation");
    for(auto bad:{std::vector<std::wstring_view>{L"--allow-capture",L"on"},{L"--show-part-chain",L"yes"},
                  {L"--capture-visible",L"off",L"--capture-visible",L"on"}}){
        bool reject=false;try{(void)display_args(bad);}catch(const std::invalid_argument&){reject=true;}need(reject,"invalid save switches");
    }
}
bool inside(UiBox b,UiBox p){return b.visible() && b.l>=p.l-.01f && b.t>=p.t-.01f && b.r<=p.r+.01f && b.b<=p.b+.01f;}
void geometry(){
    for(auto [w,h]:std::array<std::array<float,2>,4>{{{1280,720},{1920,1080},{2560,1440},{2560,1600}}})
    for(float dpi:{1.f,1.25f,1.5f,1.75f,2.f})for(bool edit:{false,true})for(bool collapsed:{false,true}){
        HudControls c;c.can_mark=true;c.can_nearest=true;
        auto f=map_drawer(w,h,dpi,c,collapsed,edit,false,true);
        auto buttons=[](const auto &rows,UiBox panel){for(size_t i=0;i<rows.size();++i){
            const auto &b=rows[i];need(inside(extent(b),panel),"button outside frame");
            need(hit_button(rows,b.x+b.w*.5f,b.y+b.h*.5f)==(b.enabled?b.action:HudAction{}),"paint / hit divergence");
            for(size_t j=0;j<i;++j)need(!overlaps(extent(b),extent(rows[j])),"overlapping hits");
        }};
        buttons(f.buttons,f.panel);
        if(!collapsed){
            auto exists=[&](A a){return std::count_if(f.buttons.begin(),f.buttons.end(),[a](auto &b){return b.action.kind==a;});};
            need(exists(A::toggle_part_chain)==1 && exists(A::toggle_allow_capture)==1 && f.buttons.size()==size_t(edit?19:17),"drawer 6 display options");
        }
        for(auto [x,y]:std::array<std::array<float,2>,5>{{{1,1},{w-1,1},{1,h-1},{w-1,h-1},{w/2,h/2}}})
        for(bool thumb:{false,true})for(bool video:{false,true}){
            HudAction toggle{A::toggle_item_done,1,3},nav{A::jump_item,1,3};
            auto s=spot_card_layout(x,y,w,h,f,thumb,toggle,nav,false,video,video?L"▶ 跳转影月月攻略 01:04":L"");
            need(inside(s.box,{8,f.safe_top,w-8,h-8}) && !overlaps(s.box,f.panel) && !overlaps(s.box,f.pill) &&
                !overlaps(s.box,{x-19,y-19,x+19,y+19}),"spot clearance");
            need(std::abs((s.box.b-s.box.t)/s.s-(spot_metrics(thumb).h+(video?38:0)))<.01f && s.buttons.size()==size_t(video?4:3),"video expansion");
            buttons(s.buttons,s.box);if(video)need(s.buttons[3].action==HudAction{A::open_video_timestamp,1,3} && pin_action(s.buttons[3].action.kind),"projected target");
        }
    }
}
}
int main() try{pure();prefs();geometry();std::cout<<"R19: Chinese titles, bounded timestamp and URL, priority spacing, chain spaces, persisted isolated preferences, 4 resolutions x 5 DPIs x drawer/card matrix passed\n";}
catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}
