#include "storage/catalog.hpp"
#include "storage/config.hpp"
#include "storage/sha256.hpp"
#include "overlay/hud_model.hpp"
#include "tests/synthetic.hpp"
#include "zip_fixture.hpp"
#include <nlohmann/json.hpp>
#include <iostream>
namespace {
using namespace tg;
using Json=nlohmann::json;

void layout_and_modes() {
    for(auto [width,height]:{std::pair{1,1},std::pair{320,240},std::pair{640,360},
                           std::pair{1280,720},std::pair{1920,1080},std::pair{3840,2160}})
    for(float dpi:{1.f,1.25f,1.5f,2.f,2.5f}) {
        const auto scale=std::min({dpi,(width-20)/560.f,height/220.f});
        const int compass=std::max(1,int(560*scale));
        const int bottom=int(19*scale)+std::max(1,int(186*scale));
        const auto box=hud::card_box(width,height,dpi,compass,bottom);
        ensure(box.w>0 && box.h>0 && box.x>=0 && box.y>=0 && box.x+box.w<=width &&
               box.y+box.h<=height,"card escaped viewport");
        ensure(std::abs(box.w*284-box.h*348)<=348,"aspect distortion");
        if(width>=640) ensure(box.y>=bottom || box.x>=(width+compass)/2,"card covered compass");
        if(width==3840) ensure(box.w==int(348*dpi) && box.h==int(284*dpi),"DPI ignored");
    }
    ensure(ready_message(2)==L"荒泷派宝箱助手已就位！切回《原神》窗口，P02 路线马上出现～" &&
           ready_message(29).find(L"P29")!=std::wstring::npos,"startup tray part");
    ensure(std::wstring_view(finish_message(Theme::itto,true))==
           L"★ 哈哈！本 P 全清完啦！按 F7 进下一未清分集！","celebration wording");
    for(auto theme:{Theme::itto,Theme::minimal})
        ensure(std::wstring_view(finish_message(theme,false)).find(L"F7")==std::wstring_view::npos,
               "advertised nonexistent next P");
    ensure(ushi_mood({},true,true)==UshiMood::celebrate,"cleared state lost to sleep");
    for(auto m:{AutoMarkMode::off,AutoMarkMode::core,AutoMarkMode::all}) {
        ensure(launch_mode(false,true,m,true)==AutoMarkMode::off &&
               launch_mode(false,false,m,true)==AutoMarkMode::off,"manual-only route unlocked");
        ensure(launch_mode(true,true,m,false)==AutoMarkMode::off,"old mode leaked into V3");
        ensure(launch_mode(true,true,m,true)==m,"explicit mode ignored");
    }
    Temp temp;
    auto cfg=temp.dir/"config.json";
    atomic_write(cfg,R"({"auto_mark_mode":"all"})");
    ensure(launch_mode(true,true,load_config(cfg).mode,false)==AutoMarkMode::off,"old config all");
    std::cout<<"DPI card bounds / tray / completion / legacy all / explicit opt-in passed\n";
}
void f7_and_identity(bool sql) {
    Temp temp;
    auto map=temp.dir/"atlas.gmap",manifest=temp.dir/"series.json";
    gt::build_map(map,1,2.,[](unsigned){return synth::terrain(360,280,21);});
    auto sha=detail::file_sha256(map);
    Json parts=Json::array();
    const auto bv="BV1BMgj6MEz4";
    for(int n:{2,3,4,5}) {
        auto file=std::to_string(n)+".groute";
        parts.push_back({{"part",n},{"title","分集"},{"role","main"},{"route",file}});
        Json item={{"id","one"},{"kind","chest"},{"hint","test"},{"t",0},
                   {"thumbnail",""},{"x",160},{"y",100},{"segment",0},{"layer",0}};
        Json route={{"format_version",1},{"map","atlas.gmap"},{"map_sha256",sha},
                    {"series",{{"bvid",bv},{"part",n}}},{"points",Json::array({item})},
                    {"waypoints",Json::array()}};
        if(n!=3) zip(temp.dir/file,route.dump());
    }
    Json meta={{"format_version",1},{"title","test"},{"parts",parts},{"bvid",bv},
               {"review_status","anchor_verified_v3"},{"auto_mark_allowed",true},
               {"auto_mark_requires_opt_in",true},{"default_scale",1.43},
               {"evidence","v3_supplied_video_routes_anchor_checked"}};
    atomic_write(manifest,meta.dump());
    PackageRequest r;r.route=manifest;
    resolve_package(r,temp.dir,temp.dir/"progress",false);
    gt_map_info mapinfo{};
    auto s=open_catalog(r,mapinfo);
    ensure(s.anchor_opt_in_requested && !s.auto_mark_allowed && !s.review_opt_in,
           "copied declaration authorized a different map");
    auto wrong=meta;wrong["auto_mark_requires_opt_in"]="true";atomic_write(manifest,wrong.dump());
    rejects([&]{load_series(manifest);},"string instead of bool accepted");
    for(auto key:{"auto_mark_allowed","auto_mark_requires_opt_in","review_status","evidence"}) {
        auto changed=meta;changed.erase(key);atomic_write(manifest,changed.dump());
        auto declined=open_catalog(r,mapinfo);
        ensure(!declined.auto_mark_allowed && !declined.anchor_opt_in_requested,"incomplete opt-in");
    }
    {
        SeriesNavigation nav(s,r.progress,sql);
        ensure(nav.part().number==2 && nav.f7_destination(3)==3,"ordinary suggestion");
        ensure(nav.mark(2,0) && !nav.navigation().cleared() && nav.navigation().remaining()==1,"skip");
        ensure(nav.step(1) && nav.mark(1,1) && nav.navigation().cleared(),"complete");
        auto n=nav.f7_destination(3);
        ensure(n==2 && nav.select(n) && nav.part().number==4,"F7 ignored catalog order or availability");
        nav.remember();
    }
    {
        SeriesNavigation nav(s,r.progress,sql);
        ensure(nav.part().number==4 && nav.startup_number()==4,"F7 choice did not persist");
        ensure(nav.mark(1,2) && nav.select(nav.f7_destination(-1)) && nav.part().number==5,
               "second F7 choice");
        ensure(nav.mark(1,3) && nav.f7_destination(0)==-1,"suggested completed P");
        std::cout<<nav.backend()<<" F7 catalog order, skip, unavailable, reload, terminal state passed\n";
    }
}
// Optional integration test uses only the local, complete V3 set. A private
// manifest copy references hardlinked/local copies without modifying originals.
void actual(const fs::path &dir) {
    Temp temp;
    auto src=dir/"series.json";
    std::ifstream input(src);
    auto meta=Json::parse(input);
    auto manifest=temp.dir/"series.json";
    auto link=[&](const fs::path &from) {
        std::error_code ec;
        auto to=temp.dir/from.filename();
        fs::create_hard_link(from,to,ec);
        if(ec) fs::copy_file(from,to);
    };
    link(dir/"snezhnaya_7_0.gmap");
    for(const auto &part:meta.at("parts"))
        if(!part.at("route").is_null()) {
            const auto name=fs::path(part.at("route").get<std::string>());
            ensure(name==name.filename() && name.extension()==".groute","invalid test archive basename");
            link(dir/name);
        }
    PackageRequest r;r.route=manifest;r.action=CatalogAction::status;
    atomic_write(manifest,meta.dump());resolve_package(r,temp.dir,temp.dir/"state",false);
    gt_map_info info{};
    const auto verify=[&](const Json &m,bool enabled) {
        atomic_write(manifest,m.dump());
        auto s=open_catalog(r,info);
        auto status=Json::parse(catalog_command(r,s));
        ensure(!s.review_opt_in && s.auto_mark_allowed==enabled && status["auto_mark_allowed"]==enabled,
               "unexpected V3 eligibility");
        if(enabled) {
            ensure(s.auto_mark_requires_opt_in && status["auto_mark_requires_opt_in"]==true &&
                   status["current"]==2 && s.parts.size()==31,"V3 opt-in missing");
            ensure(launch_mode(s.auto_mark_allowed,s.auto_mark_requires_opt_in,AutoMarkMode::all,false)==
                   AutoMarkMode::off,"V3 auto-enabled on upgrade");
        }
    };
    verify(meta,true);
    auto old=meta;old["review_status"]="unreviewed";verify(old,false);
    auto partial=meta;partial["parts"][28]["route"]=nullptr;verify(partial,false);
    auto bad=meta;bad["evidence"]="pagelist_titles_only";verify(bad,false);
    auto bypass=meta;bypass["review_status"]="reviewed";bypass["auto_mark_requires_opt_in"]=false;
    atomic_write(manifest,bypass.dump());
    ensure(!open_catalog(r,info).auto_mark_allowed,"reviewed string bypass");
    ensure(!fs::exists(temp.dir/"state"),"read-only status mutated progress");
    std::cout<<"V3 checked anchors are not a review: pinned 28, explicit launch only; "
                "unreviewed, missing P29, stale evidence, review-string bypass all denied\n";
}
}
int main(int argc,char **argv) try {
    if(argc==2) actual(fs::path(argv[1]));
    else {layout_and_modes();f7_and_identity(true);f7_and_identity(false);}
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}

