#include "app/marker_grid.hpp"
#include "app/capture_cadence.hpp"
#include "storage/config.hpp"
#include "storage/catalog.hpp"
#include "storage/sha256.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <iostream>

namespace {
using namespace tg;
using Json=nlohmann::json;
const std::string sha="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db";
void resign(Json &doc) {
    auto payload=doc.at("payload").dump();detail::Sha256 h;
    h.update({reinterpret_cast<const unsigned char*>(payload.data()),payload.size()});
    doc["sha256"]=h.finish();
}
void suite(bool sql,const fs::path &fixture) {
    Temp t;
    auto database=t.dir/"progress.sqlite",backup=t.dir/"backup.json",f=t.dir/"test.groute";
    zip(f,R"({"format_version":1,"map":"atlas.gmap","waypoints":[],"points":[]})");
    Series s;s.bvid="BV1BMgj6MEz4";s.folder=t.dir;s.verified_map_sha256=s.map_sha256=sha;
    for(int j=0;j<2;++j) {
        SeriesPart p;p.number=j+1;p.verified=true;p.progress_key=std::string(64,char('a'+j));
        p.route=std::make_unique<Route>(load_route(f));p.route->map_sha256=sha;
        Point pt;pt.id="107686";pt.x=pt.y=64;pt.kind="chest";p.route->points={pt};
        s.parts.push_back(std::move(p));
    }
    gt_map_info info{};info.width=7936;info.height=4864;info.layers=1;
    auto side=t.dir/"official_collectibles.json";
    if(!fixture.empty()) fs::copy_file(fs::is_directory(fixture)?fixture/"official_collectibles.json":fixture,side);
    else {
        Json rows=Json::array();
        for(PinId id:{PinId(107686),max_pin_id}) rows.push_back({{"id",id},{"x",64},{"y",64},{"kind","chest"},{"layer",0},{"label","reference"}});
        atomic_write(side,Json{{"format_version",1},{"map_sha256",sha},{"source","test"},{"pins",rows}}.dump());
    }
    auto pins=load_official_collectibles(s,info);
    if(!fixture.empty()) ensure(pins.size()==725,"fixture not 725 verified IDs");
    const auto id=pins.front().id,id2=pins.back().id;
    const auto number=parse_pin_id(id);
    ensure(number==107686 && pins.size()>=2 && id!=id2,"fixture identity");
    SeriesNavigation n(s,database,sql,false);n.bind_official(pins);
    // Ensure SQLite-specific exercise didn't silently take the fallback.
    ensure(std::string(n.backend())==(sql?"sqlite-wal":"atomic-json"),"unexpected test backend");
    auto flip=[&](const std::string &pin,int state,double time){return n.toggle_official(sha,pin,state,n.revision(),time);};
    auto revision=n.revision();
    ensure(!n.toggle_official(std::string(64,'f'),id,0,revision,0) && !flip("01",0,0) &&
           !flip("9007199254740992",0,0) && !flip("0",0,0) && !flip(id,1,0),"unauthenticated pin input");
    ensure(flip(id,0,10) && n.undo_is_official(),"official mark");
    ensure(!n.toggle_official(sha,id,1,revision,11),"stale click");
    ensure(n.official_count()==1 && n.official_completed()==std::vector<PinId>{number},"completed set");
    ensure(n.current()==0 && n.navigation().index()==0 && n.navigation().state(0)==0 &&
           n.at(1)->remaining()==1 && n.f7_destination(-1)==1,"official action moved route/F7");
    ensure(n.can_undo(13.999) && !n.undo(14) && n.undo(13.999) && n.official_state(id)==0,"official undo bounds");
    ensure(flip(id,0,20) && n.mark(1,21) && !n.undo_is_official() && n.undo(22) &&
           n.official_state(id)==1 && n.navigation().remaining()==1 && !n.can_undo(22),"most recent route undo");
    ensure(n.mark(2,30) && flip(id,1,31) && n.undo(32) && n.official_state(id)==1 &&
           n.navigation().state(0)==2 && !n.can_undo(32),"most recent official undo");
    ensure(flip(id2,0,40) && flip(id2,1,41),"persist explicit pending tombstone");
    ensure(n.backup(backup)==2,"export both Ps");
    auto raw=Json::parse(std::ifstream(backup));const auto rows=raw.at("payload").at("official_progress").at("rows");
    ensure(rows.size()==2 && rows.at(0).at("updated_at")>0,"backup missing official rows");
    PackageRequest r;r.action=CatalogAction::status;r.progress=database;r.verified_map_info=info;
    auto status=Json::parse(catalog_command(r,s,sql));
    ensure(status["official_total"]==pins.size() && status["official_completed"]==1 && status["official_completed_ids"]==Json::array({number}) &&
           status["parts"][0]["completed"]==0 && status["parts"][0]["skipped"]==1,"CLI status counted official as route/ignored manual state");
    auto copy=s.verified_map_sha256;s.verified_map_sha256=std::string(64,'f');
    ensure(!n.toggle_official(s.verified_map_sha256,id,0,n.revision(),41) && !n.can_undo(41),
           "stale catalog binding remained editable");
    auto wrong=Json::parse(catalog_command(r,s,sql));
    ensure(wrong["official_completed_ids"].empty() && wrong["official_total"]==0,"wrong atlas sidecar accepted");
    SeriesNavigation other(s,database,sql,false);other.bind_official({pins.front()});
    ensure(other.official_state(id)==0 && other.toggle_official(s.verified_map_sha256,id,0,other.revision(),10) &&
           other.official_count()==1,"map isolation");
    s.verified_map_sha256=copy;
    auto emptydb=t.dir/"new"/"ro.sqlite";
    r.progress=emptydb;
    ensure(Json::parse(catalog_command(r,s,sql))["official_completed"]==0 && !fs::exists(emptydb.parent_path()),"status changed disk");
    SeriesNavigation clone(s,t.dir/"restore",sql,false);clone.bind_official(pins);
    auto dirty=raw;dirty["payload"]["official_progress"]["rows"][0]["state"]=2;
    auto bad=t.dir/"bad.json";
    atomic_write(bad,dirty.dump());
    rejects([&]{clone.restore(bad);},"ignored checksum");
    resign(dirty);atomic_write(bad,dirty.dump());
    rejects([&]{clone.restore(bad);},"accepted invalid signed pin state");
    dirty=raw;dirty["payload"]["official_progress"]["map_sha256"]=std::string(64,'f');resign(dirty);atomic_write(bad,dirty.dump());
    rejects([&]{clone.restore(bad);},"cross-map restore accepted");
    ensure(clone.navigation().state(0)==0 && !clone.official_count(),"bad import partially applied");
    // Force an actual failure inside the transaction after the official
    // inserts and first route page; no half-restore on either backend.
    {
        auto raced=t.dir/"raced";
        SeriesNavigation stale(s,raced,sql,false);stale.bind_official(pins);
        Progress rival(raced,s.parts[1].progress_key,sql);
        rival.set("107686",1,true);
        rejects([&]{stale.restore(backup);},"stale multi-page merge accepted");
        SeriesNavigation checked(s,raced,sql,false);checked.bind_official(pins);
        ensure(!checked.official_count() && checked.at(0)->state(0)==0 &&
               checked.at(1)->state(0)==1,"route/official rollback was partial");
    }
    auto report=clone.restore(backup);
    ensure(report.official==2 && report.exact==1 && clone.official_count()==1 && clone.navigation().state(0)==2,
           "mixed route/official restore");
    ensure(clone.toggle_official(sha,id,1,clone.revision(),15) && clone.restore(backup).conflicts==1 &&
           !clone.official_count(),"import overwrote local explicit pending");
    auto legacy=raw;legacy["payload"]["format_version"]=1;legacy["payload"].erase("official_progress");resign(legacy);
    auto old=t.dir/"v1.json";atomic_write(old,legacy.dump());
    SeriesNavigation v1(s,t.dir/"legacy",sql,false);v1.bind_official(pins);
    ensure(v1.restore(old).exact==1 && v1.navigation().state(0)==2 && v1.official_count()==0,"legacy backup rejected");
    ensure(v1.backup(old)==2,"could not replace v1 backup");
    // A competing write that toggles twice (ABA) may not be overwritten by stale undo.
    SeriesNavigation peer(s,database,sql,false);peer.bind_official(pins);
    ensure(peer.official_count()==1 && peer.official_state(id)==1,"persistence");
    ensure(peer.toggle_official(sha,id2,0,peer.revision(),42) && peer.toggle_official(sha,id2,1,peer.revision(),42),"peer ABA");
    rejects([&]{(void)n.undo(42);},"stale undo overwrote competing edit");
    ensure(peer.official_state(id2)==0 && peer.navigation().state(0)==2,"failed undo changed route");
    // A stale live UI exports the current route + official rows together
    // from one read transaction, not a split disk/cache view.
    ensure(peer.toggle_pin(0,0,s.parts[0].progress_key,2,peer.revision(),49),"peer route write");
    auto newest=t.dir/"current.json";n.backup(newest);
    auto current=Json::parse(std::ifstream(newest));
    ensure(current["payload"]["parts"][0]["points"][0]["state"]==1,"backup used stale route cache");
    // Read-only status excludes persisted IDs removed from a new verified sidecar.
    auto doc=Json::parse(std::ifstream(side));doc["pins"].erase(doc["pins"].begin());atomic_write(side,doc.dump());
    r.progress=database;
    status=Json::parse(catalog_command(r,s,sql));
    ensure(status["official_completed"]==0 && status["official_total"]==pins.size()-1,"obsolete saved ID counted");
}
void preferences_and_cadence() {
    Temp t;auto f=t.dir/"config.json";
    ensure(!load_config(f).hide_completed,"hide default changed");
    atomic_write(f,R"({"show_other_parts_markers":true,"theme":"minimal","private":7})");
    save_r8_preferences(f,false,true,true);
    auto cfg=load_config(f);
    ensure(cfg.hide_completed && !cfg.show_other_parts_markers && cfg.show_official_pins && cfg.minimal,"group preferences");
    cfg.hide_completed=false;save_config(f,cfg);
    ensure(!load_config(f).hide_completed && Json::parse(std::ifstream(f))["private"]==7,"roundtrip unrelated key");
    save_hide_completed_preference(f,true);ensure(load_config(f).hide_completed,"scoped preference");
    atomic_write(f,R"({"hide_completed":"true"})");
    rejects([&]{load_config(f);},"invalid preference type");
    for(bool hide:{false,true}) for(int state:{0,1,2})
        ensure(visible_completion(hide,state,true) && (visible_completion(hide,state,false)==(!hide || state!=1)),
               "completion filter hid target or noncompleted");
    using namespace std::chrono_literals;
    static_assert(cadence::capture(false,true,false)==16ms && cadence::capture(false,false,false)==85ms &&
                  cadence::capture(true,true,false)==1000ms && cadence::capture(false,false,true)==220ms);
    static_assert(!cadence::probe(true,false,true,.013,0) && cadence::probe(true,false,true,.014,0) &&
                  !cadence::probe(true,false,false,.449,0) && cadence::probe(true,false,false,.450,0) &&
                  !cadence::probe(true,true,true,1,0) && !cadence::probe(false,false,true,1,0));
    ensure(parse_pin_id("9007199254740991")==max_pin_id && !parse_pin_id("9007199254740992") &&
           !parse_pin_id("-1") && !parse_pin_id("01") && !parse_pin_id("0"),"official exact integer bounds");
}
}
int main(int argc,char **argv) try {
    for(bool sql:{false,true}) suite(sql,argc>1?fs::path(argv[1]):fs::path{});
    preferences_and_cadence();
    std::cout<<"R10 SQLite/JSON: atlas/route isolation, CAS/ABA, 4s shared undo, status, v1/v2 atomic merge, 40/36ms cadence and completion filter passed\n";
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
