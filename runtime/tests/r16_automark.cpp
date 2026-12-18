#include "storage/anchor_policy.hpp"
#include "storage/catalog.hpp"
#include "storage/config.hpp"
#include "storage/sha256.hpp"
#include "app/series_navigation.hpp"
#include "overlay/theme.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
using namespace tg;
using Json=nlohmann::json;
int main(int argc,char **argv) try {
    for(auto th:{Theme::itto,Theme::minimal}) {
        const auto msg=std::wstring(cue_text(th,{Cue::auto_marked,12}).data());
        ensure(msg.find(L"自动识别已收集 #12")!=msg.npos && msg.find(L"4 秒内按 Alt+Z 撤销")!=msg.npos &&
               std::wstring(cue_text(th,{Cue::marked,12}).data())!=msg,"manual/auto feedback not distinct");
    }
    Temp t;auto cfg=t.dir/"config.json";atomic_write(cfg,R"({"auto_mark_mode":"all","hud_scale":105,"other":"keep"})");
    ensure(read_auto_choice(cfg,V4_ROUTE_KEYS)==AutoMarkMode::off,"legacy value leaked");
    for(auto mode:{AutoMarkMode::core,AutoMarkMode::all,AutoMarkMode::off}){
        save_auto_choice(cfg,V4_ROUTE_KEYS,mode);
        ensure(read_auto_choice(cfg,V4_ROUTE_KEYS)==mode && read_auto_choice(cfg,V3_ROUTE_KEYS)==AutoMarkMode::off,"mode persistence");
    }
    rejects([&]{save_auto_choice(cfg,std::string(64,'0'),AutoMarkMode::all);},"unknown consent accepted");
    std::ifstream raw(cfg);auto preserved=Json::parse(raw);
    ensure(preserved.at("hud_scale")==105 && preserved.at("other")=="keep" && preserved.at("auto_mark_mode")=="all","unrelated setting changed");
    ensure(pinned_set(V4_ROUTE_KEYS,1.46) && !pinned_set(V4_ROUTE_KEYS,1.45) && pinned_set(V3_ROUTE_KEYS,1.43) &&
           !pinned_set(std::string(64,'a'),1.46),"digest boundary");
    Fix f;f.time=10.;f.pose={50,50,NAN,.74,1,0,0,GT_LOCAL};f.local_measured=true;
    ensure(auto_fix(f,10.40) && !auto_fix(f,10.40001),"age");
    f.pose.score=.739;ensure(!auto_fix(f,10),"score");
    f.pose.score=.99;f.local_measured=false;ensure(!auto_fix(f,10.1),"heartbeat/hold");
    f.local_measured=true;f.heartbeat=10.05;ensure(!auto_fix(f,10.1),"heartbeat");
    f.heartbeat=-1;f.local_held=true;ensure(!auto_fix(f,10.1),"held");f.local_held=false;
    f.pose.status=GT_PREDICTED;ensure(!auto_fix(f,10.1),"predicted");
    f.pose.status=GT_GLOBAL;ensure(!auto_fix(f,10.1),"global");
    f.pose.status=GT_LOCAL;f.sleeping=true;ensure(!auto_fix(f,10.1),"sleep");
    if(argc>1) {
        fs::path source=argv[1],manifest=t.dir/"series.json";
        std::ifstream in(source/"series.json");auto doc=Json::parse(in);
        auto link=[&](const fs::path &file) {
            std::error_code ec;fs::create_hard_link(file,t.dir/file.filename(),ec);
            if(ec) fs::copy_file(file,t.dir/file.filename());
        };
        link(source/"snezhnaya_7_0.gmap");
        for(auto &p:doc.at("parts")) if(!p.at("route").is_null()) link(source/p.at("route").get<std::string>());
        atomic_write(manifest,doc.dump());PackageRequest req;req.action=CatalogAction::status;req.route=manifest;
        resolve_package(req,t.dir,t.dir/"state",false);gt_map_info info{};
        auto verify=[&](const Json &m,bool allowed){
            atomic_write(manifest,m.dump());
            auto s=open_catalog(req,info);auto status=Json::parse(catalog_command(req,s,false));
            ensure(s.auto_mark_allowed==allowed && status.at("auto_mark_allowed")==allowed &&
                   s.auto_scope==(allowed?V4_ROUTE_KEYS:""),"V4 identity mismatch");
            if(allowed) {
                ensure(s.auto_mark_requires_opt_in && s.parts.size()==31,"not opt-in/verified catalog");
                ensure(read_auto_choice(cfg,s.auto_scope)==AutoMarkMode::off,"default is not off");
                save_auto_choice(cfg,s.auto_scope,AutoMarkMode::core);
                ensure(read_auto_choice(cfg,s.auto_scope)==AutoMarkMode::core,"exact V4 activation not saved");
                SeriesNavigation nav(s,t.dir/"synthetic-progress.sqlite",false,false);
                auto before=nav.navigation().index();
                ensure(nav.mark(1,20.) && nav.navigation().index()!=before && nav.can_undo(23.99) && !nav.can_undo(24.)
                       && nav.undo(23.99) && nav.navigation().index()==before,"mark/advance/undo");
            }
        };
        verify(doc,true);
        auto missing=doc;missing["parts"][2]["route"]=nullptr;verify(missing,false);
        auto bad=doc;bad["evidence"]="other";verify(bad,false);
        bad=doc;bad["review_status"]="reviewed";verify(bad,false);
        // All 28 parts still parse and validate, but P29 has a different genuine route key.
        auto part=t.dir/doc["parts"][28]["route"].get<std::string>();fs::remove(part);
        auto route=Json{{"format_version",1},{"map",doc["map"]},{"map_sha256",doc["map_sha256"]},
                        {"series",{{"bvid",doc["bvid"]},{"part",29}}},{"waypoints",Json::array()},
                        {"points",Json::array({{{"id","changed"},{"hint","test"},{"thumbnail",""},{"kind","chest"},{"x",100},{"y",100},{"layer",0},{"segment",0},{"t",0}}})}};
        zip(part,route.dump());verify(doc,false);
        auto changed=open_catalog(req,info);ensure(changed.parts[28].available(),"corrupt-key fixture did not test an available route");
    }
    std::cout<<"r16 auto-mark scoped trust, persistence, measurement age"<<(argc>1?", complete authenticated V4 and altered route":"")<<" OK\n";
    return 0;
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
