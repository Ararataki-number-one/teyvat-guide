// CPU/model tests. No HWND, no game, no Direct2D/GPU timing or live progress.
#include "app/guidance.hpp"
#include "app/marker_grid.hpp"
#include "overlay/hud_model.hpp"
#include "storage/catalog.hpp"
#include "storage/config.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <iostream>
#include <new>

namespace {
bool count_allocations{};
std::size_t allocations{};
}
void *operator new(std::size_t n) {
    if(count_allocations) ++allocations;
    if(auto p=std::malloc(n?n:1)) return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n) {return ::operator new(n);}
void operator delete(void *p) noexcept {std::free(p);}
void operator delete[](void *p) noexcept {std::free(p);}
void operator delete(void *p,std::size_t) noexcept {std::free(p);}
void operator delete[](void *p,std::size_t) noexcept {std::free(p);}

namespace {
using namespace tg;
using Json=nlohmann::json;
using Clock=std::chrono::steady_clock;
void layout() {
    int n=0;
    for(auto [w,h]:{std::pair{1,1},std::pair{320,180},std::pair{640,360},std::pair{1280,720},
                    std::pair{1280,800},std::pair{1920,1080},std::pair{2560,1440},std::pair{3840,2160}})
    for(float dpi:{1.f,1.25f,1.5f,1.75f,2.f,2.5f}) {
        const auto map=w==1?Rect{}:hud_layout(w,h).map;
        auto top=hud::strip_box(w,h,dpi,map);
        auto side=hud::stack_box(w,h,dpi,map,top);
        for(auto b:{top,side}) {
            ensure(b.x>=0 && b.y>=0 && b.w>0 && b.h>0 && b.x+b.w<=w && b.y+b.h<=h,"escaped client");
        }
        ensure(std::abs(2*top.x+top.w-w)<=1,"strip not centered");
        if(w>1) {
            ensure(top.y==8 && top.x>=map.x+map.w,"strip overlaps map");
            ensure(side.y==int(.36f*h),"stack moved from 36 percent");
            ensure(side.y>=map.y+map.h && side.y>=top.y+top.h,"stack overlaps map/strip");
            ensure(std::abs(side.w*hud::stack_height-side.h*hud::stack_width)<=hud::stack_height,"aspect");
        }
        if(w==3840 || (w==1920 && dpi==1)) {
            ensure(side.x==int(20*dpi) && side.w==int(268*dpi) &&
                   side.y==int(.36f*h) && top.h==int(46*dpi),"DPI size or placement");
        }
        ++n;
    }
    ensure(hud::short_title(L"巡猎者木屋 共19个(1-19)成就数18")==L"巡猎者木屋","short chapter");
    ensure(point_reference({0,Kind::chest,55}) && !point_reference({0,Kind::chest,55.01}) &&
           !point_reference({-1,Kind::chest,5}) && !Target{0,Kind::chest,55}.valid(),"reference vs detector");
    ensure(ushi_mood({},false,false)==UshiMood::happy &&
           ushi_mood({Cue::marked},false,false)==UshiMood::celebrate &&
           ushi_mood({},true,false)==UshiMood::dozy &&
           ushi_mood({Cue::none,0,true},false,false)==UshiMood::teleport,"moods");
    std::cout<<n<<" DPI/client combinations, single-row strip, left stack, 4 moods and 55m/25m split passed\n";
}
void preferences() {
    Temp tmp;
    auto file=tmp.dir/"config.json";
    ensure(load_config(file).show_other_parts_markers,"not enabled by default");
    atomic_write(file,R"({"theme":"minimal","auto_mark_mode":"core","x-private":19,"roi":"4,2,140,140"})");
    save_marker_preference(file,marker_choice(L"off"));
    auto off=load_config(file);
    ensure(!off.show_other_parts_markers && off.minimal && off.boxes.map.w==140 &&
           off.mode==AutoMarkMode::core,"standalone preference clobbered config");
    off.show_other_parts_markers=true;
    save_config(file,off);
    ensure(load_config(file).show_other_parts_markers && Json::parse(std::ifstream(file))["x-private"]==19,
           "tray preference lost");
    rejects([]{marker_choice(L"true");},"bad CLI accepted");
    atomic_write(file,R"({"show_other_parts_markers":"false"})");
    rejects([&]{load_config(file);},"invalid marker type");
    atomic_write(file,R"({"parts":[]})");
    rejects([&]{save_marker_preference(file,true);},"wrote to data");
    std::cout<<"default, native launcher save, tray round trip, type check and unrelated keys passed\n";
}
Point item(std::string id,double x,double y,double t,int segment=0,int layer=0) {
    Point p;
    p.id=std::move(id);p.kind="chest";p.x=x;p.y=y;p.t=t;p.layer=layer;p.segment=segment;
    return p;
}
Fix measured(double x,double y,double time,int layer=0) {
    Fix fix;
    fix.pose={x,y,0,.96,1.,0,layer,GT_LOCAL};fix.time=time;fix.epoch=1;
    return fix;
}
Series synthetic(const fs::path &dir) {
    Series s;
    s.map_sha256=std::string(64,'a');
    for(int n:{2,3,4,7,8}) {
        auto file=dir/(std::to_string(n)+".groute");
        SeriesPart page;page.number=n;page.progress_key=std::string(64,char('0'+n));
        if(n!=3) {
            zip(file,R"({"format_version":1,"map":"a.gmap","waypoints":[],"points":[]})");
            page.route=std::make_unique<Route>(load_route(file));page.verified=true;
            auto &r=*page.route;
            r.map_sha256=s.map_sha256;
            if(n==2) {
                r.points={item("a",224,100,10),item("b",270,100,16),item("c",155,245,36,2),
                          item("d",222,245,46,2),item("e",230,245,55,2,1)};
                r.waypoints={{60,100,0,0,0},{120,100,5,0,0},{225,100,11,0,0},{267,100,15,0,0},
                             {300,100,17,0,0},{305,100,24,0,1},{160,245,40,0,2},{180,245,42,0,2},
                             {215,245,43,1,2},{219,245,44,0,2},{221,245,49,0,2}};
                Teleport a;
                a.x=45;a.y=100;a.kind="waypoint";a.label="entry";r.teleports.push_back(a);
                a.x=295;a.y=245;a.segment=2;a.t=40;a.kind="statue";r.teleports.push_back(a);
            } else {
                r.points={item("near",229,106,3),item("another",242,112,5),item("far",585,100,7),
                          item("layer",222,115,8,0,1),item("realm",224,98,10)};
                r.points.back().realm=Realm::shadow_realm;r.points.back().realm_index=1;
                if(n==8) r.map_sha256=std::string(64,'b'); // unrelated space
            }
        }
        s.parts.push_back(std::move(page));
    }
    return s;
}
void path_and_stage() {
    Temp tmp;
    auto series=synthetic(tmp.dir);
    SeriesNavigation s(series,tmp.dir/"progress",false,false);
    ActiveLeg leg;
    TeleportStage stage;
    auto step=[&](Fix f,double now) {
        leg.refresh(s);stage.update(s.route(),leg,f,now,1.);
    };
    step({},0);
    ensure(stage.requested() && leg.anchor() && leg.path().size()==3 &&
           leg.path().back().x==224 && leg.path().back().t==10,"first leg includes future");
    ensure(!leg.slice(measured(250,100,0).pose,8).edge_count,"future geometry leak");
    ensure(!leg.slice(measured(155,100,0,1).pose,8).edge_count,"other layer");
    auto weak=measured(45,100,1);weak.pose.score=.5;
    step(weak,1);step(measured(45,100,1),3);
    ensure(stage.requested(),"weak or expired fix dismissed map");
    step(measured(45,100,4,1),4);
    ensure(stage.requested(),"other layer dismissed map");
    step(measured(45,100,5),5);
    ensure(stage.anchored() && !stage.requested(),"remote anchor not latched");
    for(int i=6;i<=8;++i) step(measured(45,100,i),i);
    ensure(!stage.requested(),"anchor repeatedly armed at >110m");
    ensure(s.mark(1,9),"mark");
    step(measured(45,100,9),9);
    ensure(!stage.requested() && leg.path().size()==4 && leg.path().front().t==10 &&
           leg.path().back().x==270 && leg.path().back().t==16,"F9 lower/upper bound or lost latch");
    ensure(s.mark(2,10),"skip");
    step(measured(45,100,9),10);
    ensure(stage.requested() && leg.direction_only() && leg.path().size()==2 &&
           leg.path().front().x==295 && leg.path().front().t<=36 && leg.path().back().x==155,
           "cross, skipped empty segment or looked ahead");
    step(measured(295,245,11),11);
    ensure(stage.anchored(),"statue proximity");
    ensure(s.undo(11.5),"undo");
    step(measured(295,245,11),11.5);
    ensure(stage.requested() && leg.target()->id=="b" && leg.path().front().t==10,"undo stale leg");
    ensure(s.jump(3),"jump");
    step(measured(220,245,12),12);
    ensure(!stage.requested() && leg.path().size()==2 && leg.path().front().x==219,
           "bridged interruption or missed arrival");
    ensure(s.jump(4),"layer");
    step(measured(230,245,13),13);
    ensure(leg.anchor()==nullptr && leg.path().size()==1 && stage.requested(),"wrong layer map");
    ensure(s.select(series.find(4)),"part switch");
    step(measured(229,106,14),14);
    ensure(leg.path().size()==1 && !stage.requested(),"legacy point-only fallback");
    ensure(s.bulk(s.current(),true),"bulk");
    step(measured(229,106,15),15);
    ensure(!leg.target() && leg.path().empty() && !stage.requested(),"cleared stale HUD");

    ensure(s.select(0) && s.bulk(0,false),"return");
    TeleportStage corridor,threshold;
    leg.refresh(s);
    corridor.update(s.route(),leg,measured(103,110,11),11,1.);
    ensure(corridor.anchored() && !corridor.requested(),"recorded corridor failed to suppress remote map");
    threshold.update(s.route(),leg,measured(224,210,1),1,1.);
    ensure(!threshold.requested(),"110m boundary");
    threshold.update(s.route(),leg,measured(224,211,2),2,1.);
    ensure(threshold.requested(),"remote start");
    threshold.update(s.route(),leg,measured(45,100,3),3,1.);
    ensure(threshold.anchored(),"anchor latch");
    threshold.update(s.route(),leg,measured(45,100,4,1),4,1.);
    ensure(threshold.requested(),"layer departure ignored");
    threshold.update(s.route(),leg,measured(45,100,5),5,1.);
    threshold.update(s.route(),leg,measured(45,101,6),6,1.);
    ensure(threshold.anchored(),"rearm storm at anchor");
    threshold.update(s.route(),leg,measured(760,550,7),7,1.);
    ensure(threshold.requested(),"major off-route relocation ignored");
    ensure(s.mark(2,16),"same-segment F10");
    leg.refresh(s);
    ensure(s.navigation().remaining()==5 && s.navigation().skipped()==1 &&
           leg.path().front().t==10 && leg.path().back().t==16,"F10 did not advance leg");
    std::cout<<"startup/remote/cross, fresh layer, anchor latch, corridor, exact temporal cuts, F9/F10/undo passed\n";
}
void grid() {
    Temp tmp;
    auto series=synthetic(tmp.dir);
    SeriesNavigation s(series,tmp.dir/"progress",false,false);
    MarkerGrid g(series);
    auto pose=measured(224,100,1).pose;
    auto visible=[&](bool other=true){return g.query(s,pose,60,other);};
    auto v=visible();
    ensure(g.size()==20 && v.here==1 && v.away==4 && visible(false).away==0,"radius/space/absent/off");
    for(int j=0;j<v.away;++j) {
        auto p=series.parts[v.other[j].part].number;
        ensure(p==4 || p==7,"wrong P badge");
    }
    ensure(s.set_item(2,1,1) && s.set_item(2,2,2) && visible().away==3,"done vs skip");
    ensure(s.bulk(3,true) && visible().away==1,"completed P");
    ensure(s.mark(1,2),"mark failed");
    auto next=visible();
    ensure(next.here==1 && next.local[0].index==0 && next.local[0].state==1,"faint local");
    ensure(s.select(2) && visible().away==1,"current P exclusion after change");
    pose.status=GT_LOST;
    ensure(!visible().here && !visible().away,"lost pose markers");
    std::cout<<"P04/P07 badges, map/layer/realm/distance, skipped, completed, absent, toggle, P change passed\n";
}
void real(const fs::path &dir) {
    Temp tmp;
    PackageRequest q;q.route=dir/"series.json";q.action=CatalogAction::status;
    resolve_package(q,tmp.dir,tmp.dir/"state",false);
    gt_map_info info{};
    auto catalog=open_catalog(q,info);
    SeriesNavigation s(catalog,q.progress,false,false);
    ensure(s.select(catalog.find(2)) && !catalog.auto_mark_allowed,"mixed series policy");
    const auto &route=s.route();
    ensure(route.teleports.size()==6 && route.points.size()==27,"P02 expected mixed fixture");
    MarkerGrid g(catalog);
    ActiveLeg leg;
    int banners=0,legs=0,missing_samples=0;
    for(auto &a:route.teleports) {
        bool used=std::any_of(route.points.begin(),route.points.end(),
                             [&](auto &p){return same_segment(a,p);});
        banners+=used;
        ensure(!route.read_thumb(a.thumbnail).empty(),"anchor WebP missing");
    }
    ensure(banners==5,"segment with no checklist point");
    while(s.navigation().index()>=0) {
        leg.refresh(s);
        auto &p=*leg.target();
        ensure(!leg.path().empty() && leg.path().back().x==p.x && leg.path().back().y==p.y,"not exact endpoint");
        for(auto &w:leg.path()) ensure(same_segment(p,w) && w.t<=p.t,"future/cross-scope waypoint");
        ++legs;missing_samples+=leg.direction_only();
        ensure(s.mark(1,legs),"mark");
    }
    ensure(legs==27,"P02 leg count");
    ensure(s.bulk(s.current(),false),"reopen");
    leg.refresh(s);
    std::vector<gt_pose> poses;
    for(auto &part:catalog.parts) if(part.available())
        for(auto &p:part.route->points) poses.push_back(measured(p.x,p.y,0,p.layer).pose);
    ensure(g.size()==poses.size(),"series grid incomplete");
    std::vector<double> us(10000);
    int max_scan=0,max_other=0,total=0,capped=0;
    allocations=0;count_allocations=true;
    for(int i=0;i<int(us.size());++i) {
        auto &pose=poses[std::size_t(i)%poses.size()];
        auto t=Clock::now();
        auto batch=g.query(s,pose,109.2*1.43,true);
        us[i]=std::chrono::duration<double,std::micro>(Clock::now()-t).count();
        max_scan=std::max(max_scan,batch.examined);capped+=batch.capped;
        max_other=std::max(max_other,batch.away);total+=batch.away;
        (void)leg.slice(pose,109.2*1.43);
        (void)leg.refresh(s);
    }
    count_allocations=false;
    ensure(!capped,"fixture unexpectedly truncated");
    ensure(!allocations && max_other>0,"heap use on warm route/grid query or no visible badge");
    std::sort(us.begin(),us.end());
    std::cout<<"Mixed P02 6 real images / "<<banners<<" covered segments / "<<legs
             <<" exact endpoints / "<<missing_samples<<" legs without in-window samples; "
             <<"series="<<g.size()<<"; 10000 CPU grid queries only (not GPU): p50_us="<<us[4999]
             <<" p95_us="<<us[9499]<<" p99_us="<<us[9899]<<" max_examined="<<max_scan
             <<" max_other="<<max_other<<" capped="<<capped<<" total="<<total<<" warm C++ new="<<allocations<<'\n';
}
}
int main(int argc,char **argv) try {
    if(argc==2) real(argv[1]);
    else {layout();preferences();path_and_stage();grid();}
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
