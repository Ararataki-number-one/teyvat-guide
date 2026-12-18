#include "app/series_navigation.hpp"
#include "storage/config.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
namespace {
using namespace tg;
void pins(bool sqlite) {
    Temp t;auto f=t.dir/"route.groute";
    zip(f,R"({"format_version":1,"map":"demo.gmap","waypoints":[],"points":[]})");
    Series catalog;catalog.map_sha256=std::string(64,'e');
    for(int j=0;j<2;++j) {
        SeriesPart p;p.number=j+1;p.verified=true;p.progress_key=std::string(64,char('a'+j));
        p.route=std::make_unique<Route>(load_route(f));
        for(int i=0;i<3;++i) {
            Point pt;pt.id="repeat"+std::to_string(i);pt.kind="chest";pt.x=pt.y=110+i;
            p.route->points.push_back(pt);
        }
        catalog.parts.push_back(std::move(p));
    }
    SeriesNavigation s(catalog,t.dir/"progress",sqlite,false);
    const auto key0=s.part().progress_key,key1=catalog.parts[1].progress_key;
    auto rev=s.revision();
    ensure(!s.toggle_pin(1,1,key0,0,rev,10),"foreign route key");
    ensure(!s.toggle_pin(1,3,key1,0,rev,10),"outside part");
    ensure(!s.toggle_pin(-1,0,key0,0,rev,10),"official sentinel used as route");
    ensure(!s.toggle_pin(0,0,key0,2,rev,10),"state guard");
    ensure(s.toggle_pin(1,0,key1,0,rev,10),"valid foreign complete");
    ensure(s.current()==0 && s.navigation().index()==0 && s.at(0)->state(0)==0 && s.at(1)->state(0)==1 &&
           !s.can_undo(11),"cross-part write changed active/undo");
    ensure(!s.toggle_pin(0,0,key0,0,rev,11),"stale view wrote");
    ensure(s.toggle_pin(1,0,key1,1,s.revision(),12) && s.at(1)->state(0)==0,"restore foreign pin");
    ensure(s.toggle_pin(0,0,key0,0,s.revision(),13) && s.navigation().index()==1,"current toggle did not advance");
    ensure(s.can_undo(16.99) && !s.can_undo(17) && s.undo(16.99) && s.at(0)->state(0)==0 &&
           s.navigation().index()==0,"four-second undo/cursor");
    ensure(s.mark(2,20) && s.at(0)->state(0)==2 && s.toggle_pin(0,0,key0,2,s.revision(),21) &&
           s.undo(22) && s.at(0)->state(0)==2,"undo lost prior skipped state");
    Progress other(t.dir/"progress",key1,sqlite);other.set("repeat2",1);
    rejects([&]{s.toggle_pin(1,1,key1,0,s.revision(),30);},"overwrote changed disk snapshot");
    ensure(s.at(1)->state(1)==0,"failed edit changed in-memory state");
}
void config(){
    Temp t;auto f=t.dir/"config.json";
    for(auto data:{R"({"theme":"minimal","unchanged":9})",R"({"marker_filter":"future_value"})",
                   R"({"marker_filter":42})"}) {
        atomic_write(f,data);ensure(load_config(f).marker_filter==MarkerFilter::all,"old/unknown config fallback");
    }
    atomic_write(f,R"({"theme":"minimal","auto_mark_mode":"off","x-preserve":9})");
    save_filter_preference(f,MarkerFilter::wingdrop);
    auto cfg=load_config(f);ensure(cfg.marker_filter==MarkerFilter::wingdrop && cfg.minimal && cfg.mode==AutoMarkMode::off,"scoped filter corrupted legacy");
    cfg.marker_filter=MarkerFilter::chest;save_config(f,cfg);
    ensure(load_config(f).marker_filter==MarkerFilter::chest && nlohmann::json::parse(std::ifstream(f))["x-preserve"]==9,"roundtrip lost unrelated setting");
    atomic_write(f,R"({"parts":[]})");rejects([&]{save_filter_preference(f,MarkerFilter::mora);},"wrote route metadata");
}
}
int main() try {
    pins(false);pins(true);config();
    std::cout<<"R9: scoped pin identity, stale revision/state/disk guards, other-P isolation, current four-second undo and config passed\n";
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
