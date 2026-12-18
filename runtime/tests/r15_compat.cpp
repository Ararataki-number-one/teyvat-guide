// Portable production contracts. No HWND, real capture, simulated game input or personal data.
#include "zip_fixture.hpp"
#include "app/display_args.hpp"
#include "app/capture_cadence.hpp"
#include "app/minimap_locator.hpp"
#include "app/marker_grid.hpp"
#include "storage/auto_backup.hpp"
#include "capture/recovery.hpp"
#include "overlay/hud_model.hpp"
#include "overlay/hud_interaction.hpp"
#include "storage/config.hpp"
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace tg;
namespace fs=std::filesystem;
void expect(bool value,const char* message) {if(!value) throw std::logic_error(message);}
struct Isolated {
    fs::path path;
    Isolated() {
        for(int i=0;i<10;i++) {
            auto tick=std::chrono::steady_clock::now().time_since_epoch().count();
            auto p=fs::temp_directory_path()/("r15-test-"+std::to_string(tick)+"-"+std::to_string(i));
            if(fs::create_directory(p)) {path=p;return;}
        }
        throw std::runtime_error("unable to reserve test directory");
    }
    ~Isolated(){std::error_code ec;fs::remove_all(path,ec);}
};
void capture() {
    for(auto preferred:{Backend::automatic,Backend::wgc,Backend::dxgi,Backend::gdi})
      for(bool eligible:{false,true}) for(bool open:{false,true}) for(bool masked:{false,true})
        for(bool missing:{false,true}) {
            auto p=desktop_failure_policy(preferred,eligible,open,masked,missing);
            if(!open || masked) {
                expect(p.result==CaptureResult::denied && p.retry==Backend::automatic,"masked/unknown source must never retry");
            } else if(preferred==Backend::automatic && eligible && missing) {
                expect(p.result==CaptureResult::recovering && p.retry==Backend::gdi,"approved unavailable capture backend");
            } else {
                expect(p.result==CaptureResult::failed && p.retry==Backend::automatic,"unverified desktop fallback");
            }
        }
    expect(hard_latch(CapturePhase::masked) && hard_latch(CapturePhase::affinity),"protection latch");
}
void preferences() {
    auto parse=[](std::initializer_list<std::wstring_view> args){return display_args({args.begin(),args.size()});};
    auto a=parse({L"--auto-hide-menus",L"off",L"--hud-scale",L"85",L"--overlay-opacity",L"100"});
    expect(a.hide==false && a.scale==85 && a.opacity==100,"native parser");
    auto one=parse({L"--overlay-opacity",L"60"});expect(one.opacity==60 && !one.scale && !one.hide,"partial setter");
    const auto invalid=[&](std::initializer_list<std::wstring_view> args){
        try{(void)parse(args);}catch(const std::invalid_argument&){return true;}return false;
    };
    expect(invalid({}) && invalid({L"--hud-scale"}) && invalid({L"--auto-hide-menus",L"0"}) &&
           invalid({L"--auto-hide-menus",L"off",L"--auto-hide-menus",L"on"}) &&
           invalid({L"--hud-scale",L"085"}) && invalid({L"--hud-scale",L"116"}) &&
           invalid({L"--overlay-opacity",L"59"}) && invalid({L"--overlay-opacity",L"95.0"}) &&
           invalid({L"--config",L"anything"}),"strict option grammar");
    Isolated d;auto cfg=d.path/"config.json";std::ofstream(cfg)<<R"({"format_version":1,"nav_mode":"up_graph","sound_cue":false,"tag":"keep_R15"})";
    auto def=load_config(cfg);
    expect(def.overlay_opacity==95 && def.hud_scale==100 && def.auto_hide_menus,"migration defaults");
    save_display_preferences(cfg,a.opacity,a.scale,a.hide);
    auto changed=load_config(cfg);
    expect(!changed.sound_cue && !changed.auto_hide_menus && changed.hud_scale==85 && changed.overlay_opacity==100,"persisted values");
    save_display_preferences(cfg,60,{},{});auto partial=load_config(cfg);
    expect(partial.hud_scale==85 && partial.overlay_opacity==60 && !partial.auto_hide_menus,"partial persisted");
    expect(effective_opacity(60,true)>=90 && effective_opacity(60,false)==60,"edit ink contrast");
    for(bool edit:{false,true}) for(bool pin:{false,true}) for(bool board:{false,true})
      for(bool preview:{false,true}) for(bool trouble:{false,true}) {
        expect(context_hidden(true,4,edit,pin,board,preview,trouble)==(!edit && !pin && !board && !preview && !trouble),"context exemptions");
        expect(!context_hidden(true,2,edit,pin,board,preview,trouble) && !context_hidden(false,8,edit,pin,board,preview,trouble),"grace period or disabled");
      }
}
void cadence_and_locator(){
    expect(cadence::probe(true,false,false,10.16,10.,10.) && !cadence::probe(true,false,false,10.1,10.,10.),
           "bounded burst after minimap loss");
    expect(!cadence::probe(true,false,false,14.20,14.,10.) && cadence::probe(true,false,false,14.46,14.,10.),
           "idle rate restored after burst");
    expect(!cadence::probe(false,false,false,10.4,10.,10.) && !cadence::probe(true,true,false,10.4,10.,10.),
           "no probe with minimap fix or absent index");
    auto frame=std::make_unique<Buffer<240,240>>();frame->bgra.fill(0);
    expect(locator::candidates(*frame,1920,1080).empty(),"blank search must not commit");
    // A 3x3 synthetic cyan component in the bounded search; no full frame is saved.
    for(int y=80;y<=82;y++) for(int x=70;x<=72;x++){auto p=frame->at(x,y);p[0]=240;p[1]=200;p[2]=32;}
    auto candidates=locator::candidates(*frame,1920,1080);
    expect(!candidates.empty() && candidates.size()<=12 && candidates[0].w==210,"bounded candidate sizes");
    auto scan=locator::scan_region(1920,1080);
    expect(scan==Rect{0,0,672,432},"bounded locator scan");
    for(auto box:candidates) expect(box.fits(1920,1080) && box.w==box.h,"square in client");
    auto cx=candidates[0].x+105,cy=candidates[0].y+105;
    expect(std::abs(cx-200)<=1 && std::abs(cy-147)<=1,"search-region-to-client mapping");
    expect(locator::candidates(*frame,0,1080).empty(),"invalid dimensions");
    gt_pose p{200,147,0,.9,1.,0,0,GT_LOCAL};
    expect(!locator::verified(p),"never commit local-only poke");
    p.status=GT_GLOBAL;expect(locator::verified(p),"verified cold lock accepted");
    p.score=.4;expect(!locator::verified(p),"weak NCC");p.score=.9;p.layer=-1;expect(!locator::verified(p),"unknown layer");
}
void proximity_and_backups(){
    Isolated d;fs::path file=d.path/"test.groute";
    zip(file,R"({"format_version":1,"map":"atlas.gmap","waypoints":[],"points":[]})");
    Series s;s.bvid="BV1BMgj6MEz4";s.folder=d.path;s.map_sha256=s.verified_map_sha256=std::string(64,'f');
    Point target;target.x=125;target.y=100;target.id="route_focus";target.kind="chest";
    auto part=SeriesPart{};part.number=2;part.verified=true;part.progress_key=std::string(64,'e');
    part.route=std::make_unique<Route>(load_route(file));part.route->points={target};part.route->map_sha256=s.map_sha256;
    s.parts.push_back(std::move(part));
    auto db=d.path/"counter.sqlite";SeriesNavigation nav(s,db,false,false);
    Point pin=target;pin.id="817";pin.x=100;
    MarkerGrid grid(s,{pin});nav.bind_official({pin});
    gt_pose pose{100,100,0,.92,1.,0,0,GT_LOCAL};
    auto hit=grid.proximity(nav,pose,nullptr,1);
    expect(hit && hit->part==0 && hit->point->id==target.id,"focus priority at 25m");
    pose.x=82;hit=grid.proximity(nav,pose,nullptr,1);
    expect(hit && hit->part==-1 && hit->point->id==pin.id,"official fallback at 18m");
    expect(!grid.proximity(nav,pose,nullptr,1,false),"hidden official fallback disabled");
    pose.x=100;
    expect(!grid.proximity(nav,pose,&target,1,false,true),"read-only foreign route target");
    auto custom=grid.official("817");auto chosen=grid.proximity(nav,pose,custom,1,false,false);
    expect(chosen && chosen->point==custom && chosen->part==-1,"designated official focus takes precedence");
    pose.x=81.9;expect(!grid.proximity(nav,pose,nullptr,1),"outside fallback radius");
    pose.x=82;pose.status=GT_PREDICTED;expect(!grid.proximity(nav,pose,nullptr,1),"no predicted marks");
    pose.status=GT_LOCAL;pose.layer=1;expect(!grid.proximity(nav,pose,nullptr,1),"no cross-layer target");
    pose.layer=0;expect(!grid.proximity(nav,pose,nullptr,0),"no uncalibrated scale");
    expect(nav.toggle_official(s.map_sha256,pin.id,0,nav.revision(),10),"verified manual mark");
    expect(!grid.proximity(nav,pose,nullptr,1) && nav.navigation().state(0)==0,"completed pins not selected");
    expect(nav.undo(11) && nav.official_state(pin.id)==0,"independent reversible pin progress");
    using namespace std::chrono_literals;
    auto steady=std::chrono::steady_clock::time_point{20s};
    auto utc=std::chrono::system_clock::time_point{1700000000s};
    auto dir=d.path/"backups";fs::create_directory(dir);
    auto manual=dir/auto_backup::filename(utc);atomic_write(manual,"manual backup");
    auto_backup::Rolling rolling;rolling.enable(db);
    auto save=[&](const fs::path & dest){nav.backup(dest);};
    auto go=[&](auto dt){return rolling.after_mutation(save,atomic_write,steady+dt,utc+dt);};
    expect(!go(0s) && !auto_backup::owned(manual),"never overwrite colliding manual export");
    expect(!go(1s) && go(10s) && !go(20s) && !go(609s),"first save + write throttle");
    for(int i=1;i<=6;++i) expect(go(10s+i*10min),"timed rolling export");
    auto kept=auto_backup::owned_backups(dir);
    expect(kept.size()==5 && kept.front().filename()==auto_backup::filename(utc+10s+20min) &&
           kept.back().filename()==auto_backup::filename(utc+10s+60min),"keep newest five auto-generated backups");
    std::ifstream f(manual);std::string content;std::getline(f,content);
    expect(content=="manual backup","manual JSON untouched");
    auto fail=[](const fs::path&){throw std::runtime_error("unavailable");};
    expect(!rolling.after_mutation(fail,atomic_write,steady+100min,utc+100min) &&
           !go(100min+1s) && go(100min+10s),"failed export is nonfatal, bounded retry");
}
void gestures(){
    using P=PinPress;using G=PinGesture;
    expect(pin_gesture(P::right)==G::toggle && pin_gesture(P::left)==G::ignore &&
           pin_gesture(P::alt_left)==G::navigate && pin_gesture(P::middle)==G::navigate &&
           pin_gesture(P::hover)==G::hover,"map input mapping");
    auto official=RenderedRoutePin{};official.x=100;official.y=90;official.official_id="123";
    const auto kind=[&](P p,int x) {
        auto gesture=pin_gesture(p);
        return gesture==G::ignore?HudActionKind::none:
            hit_route_pin({&official,1},float(x),90,gesture==G::navigate,11.).kind;
    };
    expect(kind(P::right,111)==HudActionKind::toggle_official_pin_done &&
           kind(P::right,112)==HudActionKind::none && kind(P::alt_left,91)==HudActionKind::nav_official &&
           kind(P::middle,100)==HudActionKind::nav_official && kind(P::left,100)==HudActionKind::none,
           "painted official pin radius and direct gestures");
    auto route=official;route.part=0;route.index=5;route.official_id={};
    expect(hit_route_pin({&route,1},100.f,90.f,false,11.).kind==HudActionKind::toggle_item_done &&
           hit_route_pin({&route,1},100.f,90.f,true,11.).kind==HudActionKind::jump_item &&
           !pin_drift_ok(100,90,105,94),"route pin identity or projection drift");
    for(bool thumb:{false,true}) for(auto [w,h]:std::array<std::pair<int,int>,4>{{{180,60},{320,200},{1280,720},{2560,1600}}})
      for(int x:{0,w/2,w-1}) for(int y:{0,h/2,h-1}) {
        auto box=hover_card_box(float(x),float(y),w,h,thumb);
        expect(box.visible() && box.l>=0 && box.t>=0 && box.r<=w && box.b<=h,"hover card clipped to client");
        if(w>=800 && h>=600) expect(x<box.l || x>=box.r || y<box.t || y>=box.b,"tip obscures trigger");
      }
    expect(!hover_card_box(0,0,0,420,true).visible(),"missing hover surface");
}
void layouts() {
    for(auto [w,h]:std::array<std::pair<int,int>,3>{{{1280,720},{1920,1080},{2560,1600}}})
      for(float d:{1.f,1.5f,2.f}) for(float user:{.85f,1.f,1.15f}) for(bool edit:{false,true}) {
        float dpi=d*user;
        auto map=hud_layout(w,h).map;auto strip=hud::strip_box(w,h,dpi,map);
        int desired=hud::stack_desired(edit,false);
        auto box=hud::stack_box(w,h,dpi,map,strip,desired);
        const float k=hud::stack_transform(box.w,box.h,desired);
        expect(box.w>0 && box.h>0 && box.x>=0 && box.y>=0 && box.x+box.w<=w && box.y+box.h<=h,"stack within viewport");
        expect(std::abs(box.w-268*k)<2.f && std::abs(box.h-desired*k)<3.f,"uniform scale and clip");
    }
}
}
int main() try {
    capture();preferences();layouts();gestures();cadence_and_locator();proximity_and_backups();
    std::cout<<"R15 privacy, config, HUD geometry, proximity, backup rotation, burst and locator contracts passed\n";
    return 0;
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
