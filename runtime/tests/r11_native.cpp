#include "app/series_navigation.hpp"
#include "app/sound.hpp"
#include "storage/catalog.hpp"
#include "storage/config.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
#include <cstring>
using namespace tg;
using J=nlohmann::json;
namespace {
void run_reset(const fs::path &sidecar,bool sqlite) {
    Temp t;const auto db=t.dir/"progress.sqlite",side=t.dir/"official_collectibles.json";
    fs::copy_file(sidecar,side);
    const std::string atlas="98d251e4ba02c3b7ae605e4da00f2bfc20755cea7ebaa52c01652ce3939025db",foreign(64,'f');
    Series s;s.folder=t.dir;s.verified_map_sha256=s.map_sha256=atlas;s.bvid="BV1BMgj6MEz4";s.explicit_manifest=true;
    const auto key=std::string(64,'a');auto route=t.dir/"part.groute";
    zip(route,R"({"format_version":1,"map":"atlas.gmap","waypoints":[],"points":[]})");
    SeriesPart part;part.route=std::make_unique<Route>(load_route(route));part.route->map_sha256=atlas;
    part.number=2;part.progress_key=key;part.verified=true;
    Point p;p.id="routeonly";p.kind="chest";part.route->points={p};s.parts.push_back(std::move(part));
    gt_map_info info{};info.width=7936;info.height=4864;info.layers=1;
    auto pins=load_official_collectibles(s,info);ensure(pins.size()==725,"expected exact supplied 725 pins");
    Progress progress(db,key,sqlite);ensure(progress.sqlite()==sqlite,"selected storage backend unavailable");
    progress.set("routeonly",1);progress.remember(s.bvid,2,"routeonly");
    auto other=progress.flip_pin(foreign,17,{});auto id=parse_pin_id(pins[0].id);
    progress.flip_pin(atlas,id,{});auto tomb=parse_pin_id(pins.back().id);
    auto done=progress.flip_pin(atlas,tomb,{});progress.flip_pin(atlas,tomb,done);
    PackageRequest r;r.progress=db;r.verified_map_info=info;r.action=CatalogAction::status;
    auto call=[&]{return J::parse(catalog_command(r,s,sqlite));};auto initial=call();
    std::map<std::string,int> totals{{"chest",407},{"oculus",145},{"mora",113},{"wingdrop",42},{"spincrystal",18}};
    for(auto &[kind,count]:totals) {
        const auto done=kind==pins[0].kind?1:0;
        ensure(initial.at("official_categories").at(kind)==J{{"total",count},{"remaining",count-done},{"completed",done}},
               "incorrect sidecar/progress category");
    }
    ensure(initial.at("official_categories").size()==5 && initial.at("official_total")==725,"invented category");
    r.action=CatalogAction::reset_official;r.expected_map=atlas;r.expected_bvid=s.bvid;
    r.expected_official_revision=initial.at("official_revision").get<std::string>();
    ensure(r.expected_official_revision.size()==64,"missing immutable proof");
    auto recent=progress.flip_pin(atlas,tomb,progress.pins(atlas).at(tomb));
    progress.flip_pin(atlas,tomb,recent); // same completed IDs, later row generation
    rejects([&]{call();},"ABA official edit accepted with stale confirmation");
    r.expected_official_revision={};r.expected_map=foreign;rejects([&]{call();},"wrong map accepted");
    r.expected_map=atlas;r.expected_bvid="BV1xx0000000";rejects([&]{call();},"wrong series accepted");
    r.expected_bvid=s.bvid;r.demo=true;rejects([&]{call();},"demo reset");r.demo=false;
    s.explicit_manifest=false;rejects([&]{call();},"unverified series reset");s.explicit_manifest=true;
    fs::rename(side,t.dir/"off");rejects([&]{call();},"missing sidecar reset");
    fs::rename(t.dir/"off",side);
    auto snapshot=progress.pins(atlas);ensure(snapshot.size()==2 && snapshot.at(id).state==1,"refused command mutated db");
    rejects([&]{progress.clear_map_pins(atlas,{});},"unsynchronized destructive reset");
    r.action=CatalogAction::status;r.expected_official_revision=call()["official_revision"].get<std::string>();
    r.action=CatalogAction::reset_official;auto result=call();
    ensure(result.at("reset_official")==true && result.at("cleared")==1 && result.at("official_completed")==0 &&
           result.at("official_completed_ids").empty() && result.at("official_revision")!=r.expected_official_revision,"incorrect reset receipt");
    for(auto &[kind,count]:totals)
        ensure(result.at("official_categories").at(kind)==J{{"total",count},{"remaining",count},{"completed",0}},
               "stale post-reset counters");
    Progress reopened(db,key,sqlite);
    ensure(reopened.pins(atlas).empty() && reopened.pins(foreign)==PinRows{{17,other}} && reopened.state("routeonly")==1,
        "reset leaked into route or foreign atlas; pending tombstone retained");
    const auto cursor=reopened.cursor(s.bvid);
    ensure(cursor.part==2 && cursor.route==key && cursor.item=="routeonly","changed focus");
    r.expected_official_revision.clear();ensure(call().at("cleared")==0,"not idempotent");
}
void clips() {
    using sound::Cue;
    for(auto c:{Cue::mark,Cue::clear,Cue::undo}) {
        const auto &w=sound::wave(c);ensure(&w==&sound::wave(c),"unstable WAV buffer");
        auto w16=[&](unsigned p){return unsigned(w[p])+(unsigned(w[p+1])<<8);};
        auto w32=[&](unsigned p){return w16(p)+(w16(p+2)<<16);};
        ensure(w.size()>=44 && !std::memcmp(w.data(),"RIFF",4) && !std::memcmp(w.data()+8,"WAVEfmt ",8) &&
               !std::memcmp(w.data()+36,"data",4) && w32(4)==w.size()-8 && w32(16)==16 && w16(20)==1 &&
               w16(22)==1 && w32(24)==22050 && w32(28)==44100 && w16(32)==2 && w16(34)==16 &&
               w32(40)==w.size()-44,"not mono PCM16/22050");
        const int ms=c==Cue::clear?260:c==Cue::mark?135:95;
        ensure((w.size()-44)/2==(22050*ms+500u)/1000,"wrong clip duration");
        int peak=0;for(unsigned i=44;i<w.size();i+=2) peak=std::max(peak,std::abs(int(std::int16_t(w16(i)))));
        const auto max=c==Cue::undo?.13:.18;
        ensure(peak>32767*max*.93 && peak<=32767*max && !w16(44) && !w16(w.size()-2),"peak/envelope failure");
        std::cout<<"cue "<<ms<<"ms peak "<<peak<<"/32767\n";
    }
}
void prefs() {
    Temp t;auto path=t.dir/"config.json";
    ensure(load_config(path).sound_cue,"new config not enabled");
    atomic_write(path,R"({"theme":"minimal","other_setting":42})");
    save_r8_preferences(path,{},{},{},false);auto cfg=load_config(path);
    ensure(!cfg.sound_cue && cfg.minimal && J::parse(std::ifstream(path)).at("other_setting")==42,"unsafely changed prefs");
    cfg.sound_cue=true;save_config(path,cfg);ensure(load_config(path).sound_cue,"cannot re-enable");
    atomic_write(path,R"({"sound_cue":1})");rejects([&]{load_config(path);},"bad bool accepted");
    for(bool on:{false,true}) {
        HudControls h;h.sound_cue=on;auto buttons=nav_buttons(h);
        auto it=std::find_if(buttons.begin(),buttons.end(),[](auto &b){return b.action.kind==HudActionKind::toggle_sound_cue;});
        ensure(it!=buttons.end() && it->active==on && it->label==L"音效" && hit_button(buttons,it->x+1,it->y+1)==it->action &&
               hit_button(buttons,it->x-1,it->y+1).kind==HudActionKind::none,"sound action overlap");
    }
}
}
int main(int argc,char **argv) try {
    ensure(argc==2,"supply exact official_collectibles.json");clips();prefs();
    for(bool sql:{true,false}) run_reset(argv[1],sql);
    std::cout<<"R11 WAV/preferences/Alt action and exact 725 sidecar: both scoped reset backends, stale-proof ABA and focus isolation passed\n";
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
