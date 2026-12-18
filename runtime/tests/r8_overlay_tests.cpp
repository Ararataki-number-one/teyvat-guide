#include "app/guide_health.hpp"
#include "app/marker_grid.hpp"
#include "overlay/alpha_damage.hpp"
#include "overlay/hud_model.hpp"
#include "overlay/map_render_model.hpp"
#include "storage/config.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <iostream>

namespace {
using namespace tg;
using Json=nlohmann::json;
constexpr std::string_view atlas_sha="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db";
gt_map_info atlas_info() {gt_map_info info{};info.width=7936;info.height=4864;info.layers=1;return info;}
void schema(const fs::path &fixture) {
    Temp t;
    Series s;s.folder=t.dir;s.verified_map_sha256=atlas_sha;
    const auto file=t.dir/"official_collectibles.json";
    auto read=[&]{return load_official_collectibles(s,atlas_info());};
    ensure(read().empty(),"missing optional sidecar");
    Json valid={{"format_version",1},{"source","fixture"},{"map_sha256",atlas_sha},
                {"pins",Json::array({{{"id",1},{"kind","chest"},{"x",200.5},{"y",133.},{"layer",0},{"label","宝箱"}}})}};
    auto test=[&](const Json &doc) {atomic_write(file,doc.dump());return read();};
    ensure(test(valid).front().id=="1","valid data");
    for(const auto key:{"format_version","map_sha256","source","pins"}) {
        auto bad=valid;bad.erase(key);
        rejects([&]{test(bad);},"missing key accepted");
    }
    for(auto [key,value]:std::vector<std::pair<std::string,Json>>{{"id",-1},{"id","1"},{"x",7936.},{"y",-0.2},
            {"layer",1},{"layer",0.0},{"kind","custom"},{"label",std::string("unsafe\0text",11)},{"z",false}}) {
        auto bad=valid;bad["pins"][0][key]=value;
        rejects([&]{test(bad);},"invalid pin accepted");
    }
    auto bad=valid;bad["pins"].push_back(bad["pins"][0]);
    rejects([&]{test(bad);},"duplicate pin id");
    bad=valid;bad["map_sha256"]=std::string(64,'a');
    rejects([&]{test(bad);},"wrong map hash");
    atomic_write(file,"{\"pins\":[],\"pins\":[]}");
    rejects([&]{read();},"duplicate JSON key");
    atomic_write(file,std::string(2*1024*1024+1,' '));
    rejects([&]{read();},"size limit");
    if(!fixture.empty()) {
        fs::copy_file(fixture/"official_collectibles.json",file,fs::copy_options::overwrite_existing);
        auto pins=read();ensure(pins.size()==725 && pins.front().id=="107686","exact supplied sidecar");
        std::cout<<"official sidecar: 725 validated exact fixture pins\n";
    }
}
void prefs() {
    Temp t;
    auto f=t.dir/"config.json";
    ensure(load_config(f).show_official_pins,"default official pins");
    atomic_write(f,R"({"theme":"minimal","auto_mark_mode":"core","x-private":12,"roi":"4,2,140,140"})");
    save_r8_preferences(f,std::nullopt,false);
    auto loaded=load_config(f);
    ensure(!loaded.show_official_pins && loaded.show_other_parts_markers && loaded.minimal &&
           loaded.mode==AutoMarkMode::core && loaded.boxes.map.w==140,"preference changed other settings");
    save_r8_preferences(f,false,true);
    loaded=load_config(f);
    ensure(loaded.show_official_pins && !loaded.show_other_parts_markers,"atomic two-key update");
    loaded.show_official_pins=false;save_config(f,loaded);
    ensure(!load_config(f).show_official_pins && Json::parse(std::ifstream(f))["x-private"]==12,"persist");
    atomic_write(f,R"({"show_official_pins":"false"})");
    rejects([&]{load_config(f);},"config bool validation");
    atomic_write(f,R"({"pins":[]})");
    rejects([&]{save_r8_preferences(f,false,true);},"official sidecar config overwrite");
}
Point pt(double x,double y,int layer=0) {
    Point p;p.id="t";p.kind="chest";p.x=x;p.y=y;p.layer=layer;p.t=5;return p;
}
void render_models() {
    Temp t;
    auto file=t.dir/"01.groute";
    zip(file,R"({"format_version":1,"map":"r.gmap","waypoints":[],"points":[]})");
    Series series;series.map_sha256=atlas_sha; SeriesPart part;
    part.route=std::make_unique<Route>(load_route(file));part.verified=true;part.number=1;
    part.progress_key=std::string(64,'e');
    part.route->points={pt(200,200)};
    part.route->waypoints={{20,200,0,0,0},{120,200,4,0,0},{600,200,6,0,0}};
    series.parts.push_back(std::move(part));
    SeriesNavigation nav(series,t.dir/"progress",false,false);
    ActiveLeg leg;leg.refresh(nav);
    ensure(leg.path().size()==3 && leg.path().back().x==200,"includes future path");
    gt_pose pose{110,220,0.,.9,1.46,0,0,GT_LOCAL};
    auto lead=hud::lead_in(leg,pose,1.,200.,false);
    ensure(lead && std::hypot(lead->x-110,lead->y-200)<1e-6,"lead-in does not hit closest leg");
    pose.y=210;ensure(!hud::lead_in(leg,pose,1.,200.,false),">10m strict");
    pose.y=220;ensure(!hud::lead_in(leg,pose,1.,200.,true),"lead-in across teleport");
    pose.layer=1;ensure(!hud::lead_in(leg,pose,1.,200.,false),"lead-in across layer");
    pose.layer=0;pose.rotation=90;
    hud::MiniProjection map(pose,280,320);
    auto u=map.offset(pt(110,244));
    ensure(u.x>0 && std::abs(u.y)<1e-7,"minimap inverse transform");
    u=map.edge({35,42});ensure(std::abs(std::hypot(u.x,u.y)-map.radius+10)<1e-8,"edge cue projection");
    ensure(hud::strip_box(2560,1600,1,{83,107,280,280}).y==46 &&
           hud::strip_box(1920,1080,1,{83,107,280,280}).y==8,"tall strip geometry");
    WorldView world{};
    world.width=2400;world.height=1600;world.layer=0;world.scale=2.2;world.x=1200;world.y=3100;
    world.inliers=6;world.confirmed=8;
    auto cutoff=4.2*big_side/bigmap_crop(world.width,world.height).w;
    world.scale=std::nextafter(cutoff,0.);
    ensure(!hud::world_aggregate_zoom(world),"wide P pill before normalized 4.2");
    world.scale=cutoff;
    ensure(hud::world_aggregate_zoom(world),"wide P pill cutoff is not inclusive");
    world.scale=2.2;
    world.visible[WorldView::cols*4+5]=world.visible[WorldView::cols*4+6]=1;
    ensure(world.sx(1200)==1199.5 && world.sy(3100)==799.5,"world half-pixel origin");
    double x=0,y=0;int n=0;
    hud::world_stroke(world,{0,850},{2400,850},[&](XY a,XY b){x=a.x;y=b.x;++n;});
    ensure(n==1 && x==1000 && y==1400,"world route over unconfirmed cells");
    world.pending=true;
    hud::world_stroke(world,{0,850},{2400,850},[&](XY,XY){++n;});
    ensure(n==1,"stale full map drew route");
    AlphaTiles old,current;old.reset(2560,1600);current.reset(2560,1600);
    old.add(100,120,140,150);current.add(700,120,720,150);
    auto delta=current.plan(old);
    ensure(delta.copied_pixels()<9000 && delta.cleared_pixels()>0 && delta.dirty.left<=100 &&
           delta.dirty.right>=720,"pan retained old alpha");

    std::vector<Point> extra;
    for(int j=0;j<230;++j) extra.push_back(pt(110+j/100.,201.));
    extra.push_back(pt(110,201,1));
    MarkerGrid grid(series,std::move(extra));
    hud::Nearest<MarkerGrid::Marker,hud::official_mini_limit> mini;
    hud::Nearest<MarkerGrid::Marker,hud::official_world_limit> large;
    int refs=0;
    grid.visit(nav,0,110,200,150,30,true,true,[&](auto pin){
        if(pin.part<0) {++refs;ensure(pin.index<0,"official ID linked to progress");mini.add(pin);large.add(pin);}
    });
    ensure(refs==230 && mini.count==24 && large.count==160,"underlay scope and caps");
    grid.visit(nav,0,110,200,150,30,true,false,[&](auto pin){ensure(pin.part>=0,"off leaked official");});
    ensure(nav.navigation().completed()==0 && nav.navigation().remaining()==1,"underlay altered progress");
    ensure(guide_health(GuideHealth::world,{true,true,false,false,false,false,false,false,false})==
           GuideHealth::checking,"stale badge showed lock");
}
}
int main(int argc,char **argv) {
    try {
        schema(argc==2?fs::path(argv[1]):fs::path{});
        prefs();render_models();
        std::cout<<"R8 overlay: loader rejection, preferences, two projections, active leg, alpha damage and display caps passed\n";
        return 0;
    } catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
}
