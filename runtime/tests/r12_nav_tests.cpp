#include "app/marker_grid.hpp"
#include "app/navigator.hpp"
#include "storage/config.hpp"
#include "zip_fixture.hpp"
#include <array>
#include <chrono>
#include <iomanip>
#include <cstdlib>
#include <new>
#include <iostream>
#include <nlohmann/json.hpp>
// The solver entry point itself must not allocate after load. The optional UI
// worker separately copies a finished result to an immutable shared snapshot.
static thread_local bool count_allocations=false;
static thread_local size_t allocations=0;
void* operator new(std::size_t n){if(count_allocations)++allocations; if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p) noexcept{std::free(p);}
void operator delete[](void* p) noexcept{std::free(p);}
void operator delete(void* p,std::size_t) noexcept{std::free(p);}
void operator delete[](void* p,std::size_t) noexcept{std::free(p);}
using namespace tg;
namespace {
using J=nlohmann::json;
constexpr auto SHA="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db";
constexpr int W=992,H=608,S=8;
std::vector<unsigned char> grid(unsigned char cost=252){
    Vec data={'T','G','N','A','V','1',0,0};
    for(int n:{W,H,S,W*S,H*S})u32(data,n);
    for(int i=0;i<64;i+=2)data.push_back(std::uint8_t(std::stoi(std::string(SHA+i,2),nullptr,16)));
    data.resize(60+W*H,cost);return data;
}
void write(const fs::path& f,const Vec& b){
    std::ofstream os(f,std::ios::binary);os.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));ensure(bool(os),"write grid");
}
void set(Vec& b,int x,int y,unsigned char v){b[60+y*W+x]=v;}
NavXY at(int x,int y){return {x*8.+4,y*8.+4};}
void safe(const Navigator& n,const NavPlan& p){
    ensure(p.status==NavStatus::ready && !p.path.empty() && p.expansions<=28000,"no usable path");
    for(size_t i=1;i<p.path.size();++i)ensure(n.clear_segment(p.path[i-1],p.path[i]),"segment crosses an impassable cell");
}
void synthetic(){
    Temp t;auto f=t.dir/"nav_grid.bin",a=t.dir/"official_teleports.json";auto b=grid();
    Navigator n;ensure(!n.ready() && !n.load(f,a,SHA),"absent grid accepted");
    for(int x=0;x<150;++x)for(int y=0;y<8;++y)set(b,x,y,16);
    for(int y=0;y<7;++y)set(b,10,y,185); // only crossing is long_trip end of barrier
    set(b,2,1,252);set(b,1,2,180);set(b,4,4,9);
    for(int x=20;x<60;++x)set(b,x,5,141); // high cost stripe with cheap detour
    for(int x=120;x<150;++x)for(int y=0;y<8;++y)set(b,x,y,90); // would make TP cheap even on the 80m leg
    write(f,b);ensure(n.load(f,a,SHA) && n.anchors().empty(),"valid walking-only grid");
    ensure(!n.clear_segment(at(1,1),at(2,2)) && !n.clear_segment(at(9,2),at(11,2)),"corner/sea/void");
    auto& wall=n.plan(at(6,4),at(14,4),2);safe(n,wall);ensure(!wall.teleport && wall.meters>32,"teleported/crossed barrier");
    auto& ridge=n.plan(at(18,5),at(61,5),2);safe(n,ridge);
    for(size_t i=1;i<ridge.path.size();++i){auto x=ridge.path[i-1],y=ridge.path[i];int steps=1+int(std::hypot(x.x-y.x,x.y-y.y)*2);
        for(int k=0;k<=steps;++k){double t=double(k)/steps;int ix=int((x.x+(y.x-x.x)*t)/8),iy=int((x.y+(y.y-x.y)*t)/8);
            ensure(b[60+iy*W+ix]<42,"smoothing jumped costly ridge");}}
    auto tele=J{{"id",123},{"x",at(140,3).x},{"y",at(140,3).y},{"kind","waypoint"},{"label","Anchor"},{"layer",0}};
    J doc={{"format_version",1},{"map_sha256",SHA},{"teleports",J::array({tele})}};
    atomic_write(a,doc.dump());ensure(n.load(f,a,SHA) && n.anchors().size()==1,"anchor parse");
    auto& short_trip=n.plan(at(120,3),at(140,3),2);safe(n,short_trip);ensure(!short_trip.teleport && short_trip.meters==80,"80m must walk");
    allocations=0;count_allocations=true;auto& long_trip=n.plan(at(15,3),at(140,3),2);count_allocations=false;
    ensure(allocations==0,"plan allocated after load");safe(n,long_trip);
    ensure(long_trip.teleport && long_trip.saved_m>490 && long_trip.anchor_walk_m==0 && long_trip.path.front()==at(140,3),"500m teleport savings");
    auto& startup=n.plan({},at(137,3),2);safe(n,startup);ensure(startup.teleport && startup.saved_m<0 && startup.meters==12,"invented no-fix walk");
    Teleport video;video.x=at(20,3).x;video.y=at(20,3).y;video.label="video";
    auto& v=n.plan({},at(20,3),2,&video);safe(n,v);ensure(v.video_anchor && v.anchor_label=="video","video option not scored");
    ensure(n.plan(at(1,1),at(160,3),2).status==NavStatus::no_path &&
      n.plan(NavXY{NAN,0},at(1,1),2).status==NavStatus::invalid,"unsafe route endpoint");
    Navigator bad;
    ensure(!bad.load(f,a,std::string(64,'e')),"foreign grid hash accepted");
    auto copy=b;copy[0]='I';write(f,copy);ensure(!bad.load(f,a,SHA),"magic accepted");
    copy=b;copy[8]=0;write(f,copy);ensure(!bad.load(f,a,SHA),"width mismatch accepted");
    copy=b;copy.push_back(0);write(f,copy);ensure(!bad.load(f,a,SHA),"trailing byte accepted");
    copy=b;copy.pop_back();write(f,copy);ensure(!bad.load(f,a,SHA),"short read accepted");
    write(f,b);auto broken=doc;broken["teleports"].push_back(tele);atomic_write(a,broken.dump());ensure(!bad.load(f,a,SHA),"duplicate anchor accepted");
    broken=doc;broken["teleports"][0]["x"]=-2;atomic_write(a,broken.dump());ensure(!bad.load(f,a,SHA),"out-of-bounds anchor");
    broken=doc;broken["map_sha256"]=std::string(64,'1');atomic_write(a,broken.dump());ensure(!bad.load(f,a,SHA),"anchor hash");
    atomic_write(a,std::string(256*1024+1,' '));ensure(!bad.load(f,a,SHA),"oversized anchor file");
    atomic_write(a,doc.dump());
#ifndef _WIN32
    auto link=t.dir/"sym";fs::create_symlink(f,link);ensure(!bad.load(link,a,SHA),"symlink grid");
    auto linked=t.dir/"linked";fs::create_symlink(a,linked);ensure(!bad.load(f,linked,SHA),"symlink anchors");
#endif
    // A large winding/expensive component without landmarks: deliberate cap,
    // with no anchors and no unchecked straight line when the budget expires.
    auto wide=grid();
    for(int x=0;x<550;++x)for(int y=0;y<150;++y)set(wide,x,y,80);
    for(int x=0;x<500;++x)for(int y=200;y<340;++y)set(wide,x,y,80);
    write(f,wide);ensure(bad.load(f,{},SHA),"budget fixture load");
    auto& stopped=bad.plan(at(1,270),at(497,270),2);
    ensure(stopped.status==NavStatus::budget && stopped.expansions==28000 && stopped.path.empty(),"budget invented a route");
    auto cfg=t.dir/"config.json";ensure(load_config(cfg).navigation_mode==NavigationMode::automatic,"default navigation mode");
    atomic_write(cfg,R"({"theme":"minimal","untouched":11})");
    for(auto mode:{NavigationMode::gps,NavigationMode::video,NavigationMode::automatic}){
        save_navigation_mode_preference(cfg,mode);auto c=load_config(cfg);
        ensure(c.navigation_mode==mode && c.minimal && J::parse(std::ifstream(cfg))["untouched"]==11,"configuration not preserved");
        save_config(cfg,c);ensure(J::parse(std::ifstream(cfg))["nav_mode"]==navigation_mode_name(mode),"wrong nav_mode key");
    }
    atomic_write(cfg,R"({"nav_mode":"fish"})");rejects([&]{load_config(cfg);},"malformed mode accepted");
    ensure(nav_turn(0)==NavTurn::straight && nav_turn(-28)==NavTurn::straight && nav_turn(28)==NavTurn::straight && nav_turn(-29)==NavTurn::slight_left && nav_turn(29)==NavTurn::slight_right &&
        nav_turn(-65)==NavTurn::left && nav_turn(65)==NavTurn::right && nav_turn(125)==NavTurn::right && nav_turn(126)==NavTurn::uturn &&
        nav_turn(-125)==NavTurn::left && nav_turn(-126)==NavTurn::uturn && nav_turn(360)==NavTurn::straight,"signed cue thresholds");
    const std::array<NavXY,3> path={NavXY{0,0},{100,0},{100,100}};
    ensure(nav_cue(path,{60,0},2).turn==NavTurn::right && nav_cue(path,{60,0},2).meters==20. &&
        nav_cue(path,{100,98},2).turn==NavTurn::arrive,"cue turn/arrival distance");
    ensure(nav_lookahead(path,{90,0},2)==NavXY{100,34} && nav_lookahead(path,{0,0},2,5)==NavXY{36,0} &&
        nav_lookahead(path,{0,0},2,50)==NavXY{52,0},"lookahead arclength/clamp");
    ensure(!nav_needs_reroute(path,{30,12},{30,12},2) && nav_needs_reroute(path,{30,13},{30,13},2) &&
        nav_needs_reroute(path,{50,0},{30,0},2),"reroute thresholds");
    std::cout<<"synthetic: weighted detour, no corner cut, blocked sea/void, 80m/500m policy, no-fix, video, schema, mode, turns, lookahead passed\n";
}
Point point(std::string id,std::string kind,NavXY a){Point p;p.id=id;p.kind=kind;p.x=a.x;p.y=a.y;return p;}
double percentile(std::vector<double> v,double q){std::sort(v.begin(),v.end());return v[size_t(std::ceil(q*v.size()))-1];}
void nearest(const fs::path& dir,bool sqlite){
    Temp tmp;Series s;s.folder=dir;s.map_sha256=s.verified_map_sha256=SHA;
    auto f=tmp.dir/"P02.groute";zip(f,R"({"format_version":1,"map":"a.gmap","waypoints":[],"points":[]})");
    for(int i=0;i<3;++i){
        SeriesPart part;part.number=i+2;part.progress_key=std::string(64,char('a'+i));part.verified=true;
        part.route=std::make_unique<Route>(load_route(f));part.route->map_sha256=i==2?std::string(64,'a'):SHA;
        s.parts.push_back(std::move(part));
    }
    gt_map_info info{};info.width=7936;info.height=4864;info.layers=1;
    auto pins=load_official_collectibles(s,info);ensure(pins.size()==725,"expected 725 pins");
    auto it=std::find_if(pins.begin(),pins.end(),[](auto& p){return p.kind=="oculus";});
    ensure(it!=pins.end(),"missing real oculus");auto pp=NavXY{it->x,it->y};
    s.parts[0].route->points={point("wrong-focus","chest",pp),point("local","oculus",{pp.x+10,pp.y}),
                              point("wrong-layer","oculus",pp),point("wrong-realm","oculus",pp)};
    s.parts[0].route->points[2].layer=1;s.parts[0].route->points[3].realm=Realm::shadow_realm;
    s.parts[1].route->points={point("foreign","oculus",{pp.x+2,pp.y})};s.parts[2].route->points={point("wrong-sha","oculus",pp)};
    SeriesNavigation nav(s,tmp.dir/"progress.sqlite",sqlite,false);nav.bind_official(pins);
    MarkerGrid mg(s,pins);gt_pose pose{pp.x,pp.y,0,.97,1.,0,0,GT_GLOBAL};
    auto query=[&](bool other=true,bool official=true,MarkerFilter filter=MarkerFilter::oculus){
        return mg.nearest_uncollected(nav,pose,other,official,filter);
    };
    auto rev=nav.revision();auto a=query();ensure(a && a->part==-1 && a->point->id==it->id &&
        mg.official(it->id)==a->point && nav.revision()==rev,"nearest official didn't win");
    ensure(nav.toggle_official(SHA,it->id,0,rev,5.),"toggle real official oculus");
    ensure(query()->point->id=="foreign" && query(false,false)->point->id=="local","state/filter ignored");
    ensure(query(true,true,MarkerFilter::current_part)->point->id=="wrong-focus","current-part filter");
    ensure(nav.jump(1) && nav.mark(1,10.),"mark route target");
    ensure(!query(false,false),"collected local or other space leaked");
    std::vector<double> t;t.reserve(240);
    int sink=0;
    for(int i=0;i<240;++i){pose.x=pp.x+(i%17)*1.25;auto start=std::chrono::steady_clock::now();
        auto v=query();t.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
        sink+=bool(v);}
    ensure(sink==240,"nearest disappeared");
    std::cout<<"nearest real725 "<<nav.backend()<<" mean_ms=";
    double sum=0;for(auto d:t)sum+=d;std::cout<<sum/t.size()<<" p95_ms="<<percentile(t,.95)<<"\n";
    pose.status=GT_LOST;ensure(!query(),"lost pose produced nearest");
}
void assets(const fs::path& dir,const fs::path& mixed){
    Navigator n;ensure(n.load(dir/"nav_grid.bin",dir/"official_teleports.json",SHA),"actual grid failed");
    ensure(n.anchors().size()==109,"expected 109 anchors");
    const auto pins=J::parse(std::ifstream(dir/"official_collectibles.json")).at("pins");ensure(pins.size()==725,"725 pins");
    int dry=0,no_fix=0,no_path=0,cap=0,anchor_ok=0;
    for(const auto& pin:pins){
        NavXY pt{pin.at("x"),pin.at("y")};
        auto& here=n.plan(pt,pt,2.);safe(n,here);ensure(!here.teleport && here.meters==0,"nonzero self-walk");++dry;
        auto& from=n.plan({},pt,2.);
        if(from.status==NavStatus::ready){safe(n,from);ensure(from.teleport && from.saved_m<0,"no-fix false savings");++anchor_ok;}
        else if(from.status==NavStatus::no_fix)++no_fix;
        else if(from.status==NavStatus::budget)++cap;
        else if(from.status==NavStatus::no_path)++no_path;
        else ensure(false,"unexpected no-live status");
    }
    for(auto& a:n.anchors()){auto& p=n.plan(a.point,a.point,2.);safe(n,p);ensure(p.meters==0,"anchor not dry");}
    std::cout<<"atlas: dry="<<dry<<" anchors=109/109. No-fix access: anchor="<<anchor_ok<<" no-anchor="<<no_fix
             <<" no_path="<<no_path<<" budget="<<cap<<"\n";
    ensure(no_fix==53 && anchor_ok>600,"island component results changed");
    nearest(dir,true);nearest(dir,false);
    if(mixed.empty())return;
    auto p2=load_route(mixed/"P02.groute"),p4=load_route(mixed/"P04.groute"),p9=load_route(mixed/"P09.groute");
    auto xy=[](const Waypoint& w){return NavXY{w.x,w.y};};
    auto r=[&](const char* name,NavXY from,const Point& dest,const Route& route,bool expected_tp){
        auto* v=route.teleport_for(dest.segment);
        std::vector<double> times;
        for(int i=0;i<50;++i){auto start=std::chrono::steady_clock::now();auto& plan=n.plan(from,xy(dest),2.,v);
            times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
            safe(n,plan);ensure(plan.teleport==expected_tp && plan.path.back()==xy(dest),"real route decision");
            if(!i)std::cout<<name<<" from=("<<from.x<<","<<from.y<<") to=("<<dest.x<<","<<dest.y<<") straight_m="
                <<std::hypot(from.x-dest.x,from.y-dest.y)/2.<<" tele="<<plan.teleport<<" anchor=("<<plan.anchor.x<<","<<plan.anchor.y
                <<") walk_m="<<plan.meters<<" saved_m="<<plan.saved_m<<" exp="<<plan.expansions<<" raw_steps="<<plan.raw_steps<<" pulled="<<plan.pulled_vertices<<" rendered="<<plan.path.size();
        }
        std::cout<<" p50_ms="<<percentile(times,.5)<<" p95_ms="<<percentile(times,.95)<<"\n";
    };
    r("Beach-P02#1",{508.9,4463.5},p2.points[0],p2,false);r("Snow-P02#2",{924,4144},p2.points[1],p2,true);
    r("P02#2-P04#1",xy(p2.points[1]),p4.points[0],p4,true);r("WestBeach-P09#4",{508.9,4463.5},p9.points[3],p9,true);
    int count=0;for(auto& ent:fs::directory_iterator(mixed))if(ent.path().extension()==".groute"){
        auto route=load_route(ent.path());for(auto& p:route.points){auto a=xy(p);safe(n,n.plan(a,a,2));++count;}}
    ensure(count==436,"unexpected mixed route total");std::cout<<"real mixed route coordinates "<<count<<" dry (does not establish 3D traversability)\n";
}
}
int main(int argc,char** argv)try{
    std::cout<<std::fixed<<std::setprecision(4);synthetic();if(argc>1)assets(fs::absolute(argv[1]),argc>2?fs::absolute(argv[2]):fs::path{});
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
