#include "app/gps_worker.hpp"
#include "zip_fixture.hpp"
#include "overlay/hud_interaction.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

static void check(bool good,const char *reason) {
    if(!good) throw std::runtime_error(reason);
}

int main(int argc,char **argv) try {
    using namespace std::chrono_literals;
    using namespace tg;
    check(argc==2,"missing R12 fixture directory");
    const auto data=std::filesystem::path(argv[1]);
    HudControls controls;
    controls.free=true;controls.can_nearest=true;
    using A=HudActionKind;
    for(const auto mode:{NavigationMode::automatic,NavigationMode::gps,NavigationMode::video}) {
        controls.navigation_mode=mode;
        auto strip=strip_buttons(controls),side=nav_buttons(controls),world=map_toolbar(1920,1080,controls);
        for(const auto* row:{&strip,&side,&world}) {
            bool nearest=false;
            for(const auto &b:*row) {
                for(auto ch:b.label) {
                    const auto cp=static_cast<unsigned>(ch);
                    check(cp<=0xffff && (cp<0xd800 || cp>0xdfff),"non-BMP/surrogate HUD label");
                }
                if(b.action.kind==A::nearest) {
                    check(hit_button(*row,b.x+b.w*.5f,b.y+b.h*.5f).kind==A::nearest,
                          "nearest action not hittable");
                    nearest=true;
                }
            }
            check(nearest,"nearest missing from HUD surface");
        }
    }

    auto inspect=[](GpsWorker &w) {
        for(int i=0;i<2500;++i) {
            if(auto p=w.read()) return p;
            std::this_thread::sleep_for(2ms);
        }
        throw std::runtime_error("GPS worker did not publish");
    };
    const std::string sha="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db";
    const Waypoint beach{508.9,4463.5},snow{924,4144};
    auto point=[](double x,double y){Point p;p.x=x;p.y=y;return p;};
    const auto first=point(549.31,4373.65),second=point(1141.5,3856.5);
    Temp tmp;
    auto file=tmp.dir/"s.groute";
    zip(file,R"({"format_version":1,"map":"map.gmap","points":[],"waypoints":[]})");
    Series series;series.map_sha256=series.verified_map_sha256=sha;
    SeriesPart part;part.route=std::make_unique<Route>(load_route(file));part.verified=true;
    part.route->map_sha256=sha;
    part.route->waypoints={{100,100,0},{150,100,1},{200,100,2}};
    series.parts.push_back(std::move(part));UpTrailGraph graph(series,2.);
    GpsWorker w(data,sha,&graph);
    using M=NavigationMode;
    auto wait_submit=[&](const Waypoint &from,const Point &g,M m){
        w.submit(from,g,-1,2.,nullptr,m,false);return inspect(w);
    };
    // Graph success AND failure while a real validated terrain sidecar is present.
    const Waypoint start{100,100}; const auto end=point(200,100);
    auto rec=wait_submit(start,end,M::up_graph);
    check(rec->source==TrailSource::recorded && rec->path.size()>=2 && rec->meters==50. &&
          rec->provenance.size()+1==rec->path.size(),"graph snapshot/source");
    for(size_t i=1;i<rec->path.size();++i) check(trail_ink(*rec,i,2.)==TrailInk::forward,"forward ink");
    auto rev=wait_submit(Waypoint{200,100},point(100,100),M::up_graph);
    check(rev->source==TrailSource::recorded && trail_ink(*rev,1,2.)==TrailInk::reverse,"reverse not distinguished");
    auto preferred=wait_submit(start,end,M::terrain_guess);
    check(preferred->source==TrailSource::recorded,"explicit terrain bypassed available graph");
    auto bearing=wait_submit(beach,first,M::up_graph);
    check(bearing->source==TrailSource::bearing && bearing->path.empty() && bearing->suggestion &&
        !bearing->anchor_label.empty(),"missing graph: bearing and official anchor only");
    auto other=first;other.realm=Realm::shadow_realm;
    auto realm=wait_submit(beach,other,M::up_graph);
    check(realm->path.empty() && !realm->suggestion,"wrong-space anchor");
    auto video=wait_submit(beach,first,M::video);
    check(video->path.empty() && w.grid_load_attempts()==0,"default/video touched terrain raster");
    // Existing R12 terrain behavior remains available only on explicit opt-in.
    w.submit(snow,second,-1,2.,nullptr,M::terrain_guess,false);
    w.submit(beach,first,-1,2.,nullptr,M::terrain_guess,false);
    auto walking=inspect(w);
    check(walking->source==TrailSource::estimated && w.grid_load_attempts()==1 &&
          walking->status==NavStatus::ready && !walking->teleport,"newest request should prefer local estimated walk");
    check(walking->path.front()==NavXY{beach.x,beach.y} && walking->path.back()==NavXY{first.x,first.y},"old target or unmeasured origin");
    check(trail_ink(*walking,1,2.)==TrailInk::estimate,"estimated ink");
    w.submit(std::nullopt,second,-1,2.,nullptr,M::terrain_guess,false);
    auto via=inspect(w);
    check(via->status==NavStatus::ready && via->teleport,"no measured pose should plan from tested anchor");
    check(via->path.front()==via->anchor && via->path.back()==NavXY{second.x,second.y} && via->saved_m<0,"map center invented");
    auto again=wait_submit(beach,first,M::up_graph);
    check(again->source==TrailSource::bearing && again->path.empty(),"estimated result leaked on switch back");
    GpsWorker missing(data,std::string(64,'0'),nullptr);
    missing.submit(beach,first,-1,2.,nullptr,M::terrain_guess,false);
    auto no_grid=inspect(missing);
    check(no_grid->status==NavStatus::no_grid && no_grid->path.empty() && !no_grid->suggestion,"mismatching atlas must not yield path or anchor");
    std::cout << "R13 worker: recorded/failed default zero raster loads, reverse ink, official/realm, video, explicit estimate, generation and no-fix passed\n";
    return 0;
} catch(const std::exception &e) {
    std::cerr << "R12 worker: " << e.what() << '\n';
    return 1;
}
