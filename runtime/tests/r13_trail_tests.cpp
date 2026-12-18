#include "app/marker_grid.hpp"
#include "app/nav_args.hpp"
#include "storage/config.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <new>
#include <set>
using namespace tg;
using J=nlohmann::json;
static thread_local bool measuring=false;
static thread_local size_t allocs=0;
void* operator new(std::size_t n){if(measuring)++allocs;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{std::free(p);}
void operator delete[](void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}
void operator delete[](void* p,std::size_t)noexcept{std::free(p);}
namespace {
constexpr auto sha="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db";
using Clock=std::chrono::steady_clock;
// Single-threaded CLI. On this Linux benchmark, thread CPU time excludes
// unrelated build jobs and scheduler stalls; wall times are reported too.
double cpu_ms() {
#ifdef __linux__
    timespec t{};clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return 1e3*t.tv_sec+1e-6*t.tv_nsec;
#else
    return 1e3*std::clock()/CLOCKS_PER_SEC;
#endif
}
double elapsed(Clock::time_point t){return std::chrono::duration<double,std::milli>(Clock::now()-t).count();}
double pct(std::vector<double> v,double f){std::sort(v.begin(),v.end());return v[size_t(std::ceil(f*v.size()))-1];}
Waypoint w(double x,double y,int seg=0){Waypoint v;v.x=x;v.y=y;v.segment=seg;return v;}
Point point(Waypoint x,std::string id="item"){Point p;static_cast<Waypoint&>(p)=x;p.kind="chest";p.id=std::move(id);return p;}
Teleport tp(Waypoint x){Teleport p;static_cast<Waypoint&>(p)=x;p.kind="waypoint";p.label="author";return p;}
Series empty(){Series s;s.map_sha256=s.verified_map_sha256=sha;return s;}
Route& part(Series& s,const fs::path& path) {
    SeriesPart q;q.verified=true;q.route=std::make_unique<Route>(load_route(path));
    q.progress_key=q.route->key;q.number=int(s.parts.size())+2;s.parts.push_back(std::move(q));
    return *s.parts.back().route;
}
bool close(double a,double b){return std::abs(a-b)<1e-7;}
bool has(const UpTrailPlan& p,TrailKind k){return std::any_of(p.legs.begin(),p.legs.end(),[&](auto& e){return e.kind==k;});}
double len(NavXY a,NavXY b){return std::hypot(a.x-b.x,a.y-b.y);}
void verify_plan(const UpTrailPlan& plan,const Waypoint& target,double ppm){
    if(!plan.reached){ensure(plan.legs.empty() && !plan.teleport && !plan.anchor && plan.saved_m<0,"invented route");return;}
    double m=0,ok=0;
    for(size_t i=0;i<plan.legs.size();++i){const auto& l=plan.legs[i];if(i)ensure(plan.legs[i-1].b==l.a,"path discontinuity");
        double d=len(l.a,l.b)/ppm;ensure(d>0 && std::isfinite(d),"empty/invalid leg");m+=d;
        if(l.kind==TrailKind::forward)ok+=d;
        if(l.kind==TrailKind::lead)ensure(i==0 && d<=30.000001,"lead limit");
        if(l.kind==TrailKind::anchor)ensure(i==0 && plan.teleport && d<=60.000001,"anchor limit");
        if(l.kind==TrailKind::junction)ensure(d<=18.000001,"junction limit");
        if(l.kind==TrailKind::tail)ensure(i+1==plan.legs.size() && d<=45.000001,"tail limit");
    }
    if(!plan.legs.empty())ensure(plan.legs.back().b==NavXY{target.x,target.y},"target mismatch");
    ensure(close(m,plan.meters) && close(ok,plan.confirmed_m),"physical meters include penalties");
    if(plan.teleport)ensure(plan.anchor && (plan.legs.empty() || plan.legs.front().a==NavXY{plan.anchor->x,plan.anchor->y}),"teleport gap painted");
    if(plan.saved_m>=0)ensure(plan.teleport && close(m,ok),"fictional savings");
}
// Metadata archive contains exact route.json but not images. Rehydrate
// disposable stored test .groute archives with untouched JSON + one tiny
// black 480x270 lossless WebP reused for all referenced thumbnail names.
// Production load_route checks CRCs, ordering, scopes and segment anchors.
void metadata_zip(const fs::path& f,std::string raw,const J& j) {
    static const std::string black=[]{
        std::string hex="5249464624000000574542505650384c180000002fdf414300071011fd0f0028d2ffff14d1ffd4fffef77fd2",bytes;
        for(size_t i=0;i<hex.size();i+=2)bytes+=char(std::stoi(hex.substr(i,2),nullptr,16));return bytes;
    }();
    Vec local,central;int files=0;
    auto add=[&](const std::string& name,const std::string& bytes){
        auto size=uint32_t(bytes.size()),sum=crc(bytes),off=uint32_t(local.size());++files;
        auto fields=[&](Vec& out){u16(out,0);u16(out,0);u16(out,0);u16(out,0);u32(out,sum);
            u32(out,size);u32(out,size);u16(out,uint16_t(name.size()));u16(out,0);};
        u32(local,0x04034b50);u16(local,20);fields(local);local.insert(local.end(),name.begin(),name.end());
        local.insert(local.end(),bytes.begin(),bytes.end());
        u32(central,0x02014b50);u16(central,20);u16(central,20);fields(central);
        u16(central,0);u16(central,0);u16(central,0);u32(central,0);u32(central,off);
        central.insert(central.end(),name.begin(),name.end());
    };
    add("route.json",raw);std::set<std::string> names;
    for(auto key:{"points","teleports"})for(auto& p:j.at(key)){auto n=p.at("thumbnail").get<std::string>();if(!n.empty())names.insert(n);}
    for(auto& n:names)add(n,black);
    auto off=uint32_t(local.size());local.insert(local.end(),central.begin(),central.end());
    u32(local,0x06054b50);u16(local,0);u16(local,0);u16(local,files);u16(local,files);u32(local,central.size());u32(local,off);u16(local,0);
    std::ofstream out(f,std::ios::binary);out.write(reinterpret_cast<const char*>(local.data()),std::streamsize(local.size()));ensure(bool(out),"zip write");
}
void synthetic(){
    Temp tmp;auto f=tmp.dir/"demo.groute";zip(f,R"({"format_version":1,"map":"a.gmap","waypoints":[],"points":[]})");
    auto s=empty();auto& r=part(s,f);
    r.waypoints={w(0,0),w(50,0),w(100,0),w(150,0),w(200,0),w(400,0)};r.teleports={tp(w(0,0))};
    auto& b=part(s,f);b.waypoints={w(208,0,1),w(258,0,1)};
    auto& wrong=part(s,f);wrong.waypoints={w(260,0),w(310,0)};wrong.map_sha256=std::string(64,'b');
    auto& c=part(s,f);c.waypoints={w(900,0),w(950,0)};c.teleports={tp(w(895,0))};
    auto& d=part(s,f);d.waypoints={w(954,0),w(975,0)};for(auto& e:d.waypoints)e.realm=Realm::shadow_realm,e.realm_index=1;
    auto& e=part(s,f);e.waypoints=d.waypoints;for(auto& x:e.waypoints)x.realm_index=2;
    auto& z=part(s,f);z.waypoints=d.waypoints;for(auto& x:z.waypoints)x.layer=1;
    auto& bad=part(s,f);bad.waypoints={w(254,0),w(256,0)};s.parts.back().verified=false;
    UpTrailGraph graph(s,1);auto u=w(100,0);auto g=point(w(0,0));
    auto p=[&](const Waypoint* a,const Point& goal,int k)->const UpTrailPlan&{
        auto& res=graph.plan(a,goal,k);verify_plan(res,goal,1);return res;
    };
    auto& back=p(&u,g,0);ensure(back.reached && !back.teleport && has(back,TrailKind::reverse) && close(back.weighted_walk,135),"100m reverse cost/short-trip protection");
    auto forward=w(50,0);g=point(w(90,0));auto& ahead=p(&forward,g,0);
    ensure(ahead.reached && !ahead.teleport && !has(ahead,TrailKind::reverse) && close(ahead.weighted_walk,40),"forward cost");
    u=w(150,0);g=point(w(258,0,1));auto& cross=p(&u,g,1);
    ensure(cross.reached && !cross.teleport && has(cross,TrailKind::junction) && close(cross.confirmed_m,100) && close(cross.weighted_walk,111),"cross-part inferred gap/penalty");
    u=w(175,3);g=point(w(190,5));auto& mid=p(&u,g,0);
    ensure(mid.reached && !mid.teleport && has(mid,TrailKind::lead) && has(mid,TrailKind::tail) && close(mid.confirmed_m,15),"interior projection fabricated/omitted connector");
    u=w(923,0);g=point(w(200,0));auto& dis=p(&u,g,0);ensure(dis.reached && dis.teleport && dis.anchor==&r.teleports.front() && dis.saved_m<0,"disconnected/incorrect TP");
    g=point(w(947,0));auto& anchor=p(nullptr,g,3);ensure(anchor.reached && anchor.teleport && has(anchor,TrailKind::anchor) && anchor.saved_m<0,"spawned on trail without anchor gap");
    u=w(140,30);g=point(w(141,45));auto& near=p(&u,g,-1);
    ensure(near.reached && !near.teleport && has(near,TrailKind::tail) && has(near,TrailKind::lead),"inclusive live/official limit");
    g.y=45.00001;ensure(!p(&u,g,-1).reached,"beyond official radius");
    g=point(w(150,0));u.y=30.00001;ensure(p(&u,g,0).teleport,"overlong lead offered");
    g.y=25;ensure(graph.on_trail(g,0),"25m route projection");g.y=25.00001;ensure(!p(nullptr,g,0).reached,"route projection too long");
    g=point(w(300,0));ensure(!p(&u,g,2).reached,"foreign atlas");
    g=point(w(955,0));g.realm=Realm::shadow_realm;g.realm_index=1;
    ensure(!p(&u,g,4).reached && graph.stats().cross_part_junctions==1,"realm/index/layer leak");
    g=point(w(400,0));ensure(!p(nullptr,g,0).reached && !graph.on_trail(point(w(300,0)),0),"bridged long sequential jump");
    u=w(400,0);ensure(p(&u,g,0).reached && p(&u,g,0).legs.empty(),"isolated recorded sample lost");
    s.verified_map_sha256.clear();UpTrailGraph none(s,1);ensure(none.stats().nodes()==0 && !none.on_trail(g,0),"unverified atlas");s.verified_map_sha256=sha;
    // Refuse an apparent yellow shortcut across an unrecorded gap when a
    // forward walk on the same complete run exists, even when much longer.
    auto loop=empty();auto& l=part(loop,f);l.waypoints={w(0,0),w(0,70),w(15,70),w(15,0)};
    auto& q=part(loop,f);q.waypoints={w(6,0,1)};UpTrailGraph lg(loop,1);u=w(0,0);g=point(w(15,0));
    auto& lp=lg.plan(&u,g,0);ensure(lp.reached && close(lp.confirmed_m,155) && close(lp.weighted_walk,155),"inferred shortcut replaces complete forward recording");
    auto line=empty();auto& ln=part(line,f);ln.waypoints={w(0,0),w(75,0),w(150,0),w(200,0)};ln.teleports={tp(w(150,0))};
    UpTrailGraph lawn(line,1);u=w(0,0);g=point(w(200,0));auto& save=lawn.plan(&u,g,0);
    ensure(save.teleport && close(save.saved_m,150),"safe measured savings");
    u.y=2;ensure(lawn.plan(&u,g,0).saved_m<0,"savings based on inferred lead");
    auto cfg=tmp.dir/"cfg.json";ensure(load_config(cfg).navigation_mode==NavigationMode::up_graph,"new default");
    for(auto [old,mode]:{std::pair{"auto",NavigationMode::up_graph},{"gps",NavigationMode::terrain_guess},{"video",NavigationMode::video}}){
        atomic_write(cfg,J{{"nav_mode",old},{"other",78}}.dump());auto config=load_config(cfg);ensure(config.navigation_mode==mode,"legacy migration");
        save_config(cfg,config);auto j=J::parse(std::ifstream(cfg));ensure(j["nav_mode"]==navigation_mode_name(mode) && j["other"]==78,"mode roundtrip");
    }
    ensure(nav_arg(L"up_graph")==nav_arg(L"auto") && nav_arg(L"terrain_guess")==nav_arg(L"gps"),"CLI migration");
    // An off-trail official is nearer; graph mode prefers the reachable
    // authored point without moving focus or mutating progress.
    auto pick=empty();auto& rt=part(pick,f);rt.waypoints={w(100,0),w(160,0)};rt.teleports={tp(w(100,0))};
    rt.points={point(w(160,0),"chest_1")};std::vector<Point> extras={point(w(0,0),"123")};
    SeriesNavigation nav(pick,tmp.dir/"progress",false,false);nav.bind_official(extras);MarkerGrid grid(pick,extras);
    UpTrailGraph pg(pick,1);gt_pose pose{};pose.status=GT_GLOBAL;
    auto choose=[&](bool use){return grid.nearest_uncollected(nav,pose,true,true,MarkerFilter::all,use?&pg:nullptr);};
    ensure(choose(false)->part==-1 && choose(true)->part==0,"nearest ignored trail access");
    ensure(nav.mark(1,1) && choose(true)->part==-1,"nearest ignored completion/fallback");
}
// Independent verifier against raw sample geometry: every reported coloured
// segment must be a subsegment of ONE consecutive recorded pair, in the
// stated direction (never just endpoints near some trail).
struct RawEdge {NavXY a,b;Waypoint space;};
struct RawNode {NavXY v;Waypoint space;int part;};
void evidence(const UpTrailPlan& p,const Waypoint& goal,const std::vector<RawEdge>& es,const std::vector<RawNode>& ns) {
    for(const auto& l:p.legs) {
        if(l.kind==TrailKind::forward || l.kind==TrailKind::reverse) {
            bool found=false;
            for(auto& e:es) {
                if(!e.space.same_space(goal))continue;
                double dx=e.b.x-e.a.x,dy=e.b.y-e.a.y,len2=dx*dx+dy*dy;if(len2==0)continue;
                auto proj=[&](NavXY a,double& u) {
                    u=((a.x-e.a.x)*dx+(a.y-e.a.y)*dy)/len2;
                    return u>=-1e-8 && u<=1+1e-8 && len(a,{e.a.x+u*dx,e.a.y+u*dy})<1e-6;
                };
                double start,end;
                if(proj(l.a,start) && proj(l.b,end) &&
                   (l.kind==TrailKind::forward?end>=start-1e-8:end<=start+1e-8)){found=true;break;}
            }
            ensure(found,"non-recorded geometry coloured as UP");
        } else if(l.kind==TrailKind::junction) {
            bool found=false;
            for(auto& a:ns)if(a.v==l.a && a.space.same_space(goal))
                for(auto& b:ns)if(b.v==l.b && b.space.same_space(a.space) && (a.part!=b.part || a.space.segment!=b.space.segment)){found=true;break;}
            ensure(found,"spurious inter-trail junction");
        }
    }
}
void real(const fs::path& dir) {
    Temp tmp;auto s=empty();s.folder=fs::absolute(dir);
    auto manifest=J::parse(std::ifstream(dir/"series.json"));
    ensure(manifest.at("map_sha256")==sha && manifest.at("bvid")=="BV1BMgj6MEz4","wrong atlas/series metadata");
    s.bvid=manifest.at("bvid");s.map=manifest.at("map");
    gt_map_info info{};info.width=7936;info.height=4864;info.layers=1;info.levels=4;info.pixels_per_meter=2.;
    int npoints=0;std::vector<RawEdge> edges;std::vector<RawNode> all;
    for(int i=2;i<=29;++i){
        std::string stem=(i<10?"0":"")+std::to_string(i);
        auto f=dir/"routes"/("p"+stem+"_route.json");std::ifstream in(f,std::ios::binary);
        ensure(bool(in),"missing one of 28 raw metadata files");
        std::string raw{std::istreambuf_iterator<char>(in),{}};auto j=J::parse(raw);
        ensure(j.at("map_sha256")==sha && j.at("pixels_per_meter")==2 && j.at("series").at("part")==i,"unexpected route");
        auto z=tmp.dir/("P"+stem+".groute");metadata_zip(z,raw,j);auto& r=part(s,z);
        ensure(r.bvid==s.bvid && r.part==i,"series cross-contamination");validate_geometry(r,s.map,info);
        npoints+=int(r.points.size());const Waypoint* prev=nullptr;
        for(auto& a:r.waypoints){
            all.push_back({{a.x,a.y},a,i});
            if(prev && a.same_space(*prev) && a.segment==prev->segment && len({a.x,a.y},{prev->x,prev->y})<=160.)
                edges.push_back({{prev->x,prev->y},{a.x,a.y},a});
            prev=&a;
        }
    }
    // These are metadata-only tests, not a verification of gameplay or
    // independently hashing 100MB of GMAP bytes. The digest is pinned here.
    auto pins=load_official_collectibles(s,info);ensure(pins.size()==725,"wrong sidecar");
    auto official=J::parse(std::ifstream(dir/"official_teleports.json"));
    ensure(official.at("map_sha256")==sha && official.at("teleports").size()==109,"wrong official anchors");
    auto start=Clock::now();double cpu=cpu_ms();UpTrailGraph graph(s,2.);auto build=elapsed(start),build_cpu=cpu_ms()-cpu;const auto& st=graph.stats();
    std::cout<<"parts="<<st.parts<<" nodes="<<st.nodes()<<" waypoints="<<st.waypoints<<" point_nodes="<<st.point_nodes
             <<"/"<<npoints<<" anchor_nodes="<<st.anchor_nodes<<" anchor_links="<<st.anchor_links<<" forward="<<st.forward_edges
             <<" reverse="<<st.reverse_edges<<" recorded_m="<<st.recorded_m<<" junction_pairs="<<st.junctions
             <<" cross_part_pairs="<<st.cross_part_junctions<<" components="<<st.components<<" build_ms="<<build<<" build_cpu_ms="<<build_cpu<<"\n";
    ensure(st.parts==28 && npoints==436 && st.waypoints==1692 && st.anchor_nodes==74 && st.anchor_links==64 &&
           st.forward_edges==1617 && st.reverse_edges==1617 && st.junctions==3006 && st.cross_part_junctions==299,
           "graph/source mismatch");
    double raw_m=0;for(auto& e:edges)raw_m+=len(e.a,e.b)/2.;ensure(close(raw_m,st.recorded_m),"recorded distance mismatch");
    size_t on=0,off=0,anchored=0,route_reached=0;std::vector<double> times,cpu_times,route_times;std::array<int,6> kinds{};
    auto timed=[&](const Waypoint* live,const Point& target,int part)->const UpTrailPlan&{
        size_t before=allocs;auto t=Clock::now();double c=cpu_ms();measuring=true;auto& result=graph.plan(live,target,part);measuring=false;
        auto duration=elapsed(t);cpu_times.push_back(cpu_ms()-c);times.push_back(duration);if(part>=0)route_times.push_back(duration);ensure(allocs==before,"allocated in graph.plan");
        verify_plan(result,target,2.);return result;
    };
    for(int part=0;part<28;++part){
        auto& r=*s.parts[part].route;int i=0;
        for(auto& target:r.points){
            const auto& src=all[(137*++i+95*part)%all.size()].space;
            auto& mixed=timed(&src,target,part);
            evidence(mixed,target,edges,all);route_reached+=mixed.reached;
            for(auto& l:mixed.legs)++kinds[int(l.kind)];
            auto& same=timed(&target,target,part);ensure(same.reached==graph.on_trail(target,part),"self plan coverage");
            auto& startup=timed(nullptr,target,part);anchored+=startup.reached;
            ensure(!startup.reached || (startup.teleport && startup.saved_m<0),"no-fix savings");
        }
    }
    for(auto& pin:pins) {
        // Brute-force nearest-point oracle (outside timed section).
        NavXY target{pin.x,pin.y};double expected=1e100;
        for(auto& n:all)if(n.space.same_space(pin))expected=std::min(expected,len(n.v,target)/2.);
        for(auto& e:edges)if(e.space.same_space(pin)){
            double dx=e.b.x-e.a.x,dy=e.b.y-e.a.y,den=dx*dx+dy*dy;if(!den)continue;
            double u=std::clamp(((target.x-e.a.x)*dx+(target.y-e.a.y)*dy)/den,0.,1.);
            expected=std::min(expected,len({e.a.x+u*dx,e.a.y+u*dy},target)/2.);
        }
        bool near=graph.on_trail(pin,-1);ensure(near==(expected<=45.),"independent coverage oracle");
        on+=near;off+=!near;auto& out=timed(&pin,pin,-1);
        // A pin 30..45m from the trail needs a connected anchor if using
        // itself as the live fix; proximity to target is not a start fix.
        if(!near)ensure(!out.reached && out.legs.empty(),"fabricated far pin path");
        else if(out.reached){
            evidence(out,pin,edges,all);
            if(expected>1e-7)ensure(!out.legs.empty() && out.legs.back().kind==TrailKind::tail &&
                close(len(out.legs.back().a,target)/2.,expected),"official connector missing or not shortest");
        }
    }
    std::cout<<"route_mixed_reached="<<route_reached<<" route_no_fix_reached="<<anchored<<" official_near="<<on<<" official_far="<<off
             <<" mixed_legs(fwd/rev/junction/anchor/lead/tail)=";
    for(auto n:kinds)std::cout<<n<<' ';
    auto p95=pct(times,.95);std::cout<<"queries="<<times.size()<<" allocations="<<allocs<<" p50_ms="<<pct(times,.50)
             <<" p95_ms="<<p95<<" p99_ms="<<pct(times,.99)<<" max_ms="<<pct(times,1.)
             <<" route_only_p95_ms="<<pct(route_times,.95)<<" cpu_p95_ms="<<pct(cpu_times,.95)<<" cpu_max_ms="<<pct(cpu_times,1.)<<"\n";
    ensure(on && off && kinds[0] && kinds[1] && kinds[2] && p95<.5,"route evidence or p95 query budget failed");
}
}
int main(int argc,char** argv)try{
    ensure(argc==2,"expected directory with all 28 raw route JSON files");std::cout<<std::fixed<<std::setprecision(5);
    synthetic();real(argv[1]);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
