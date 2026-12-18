#include "storage/catalog.hpp"
#include "storage/config.hpp"
#include "storage/sha256.hpp"
#include "overlay/hud_model.hpp"
#include "tests/synthetic.hpp"
#include <nlohmann/json.hpp>
#include "zip_fixture.hpp"
#include <iostream>
namespace {
using namespace tg;
using Json=nlohmann::json;

void parse_and_preferences() {
    auto parse=[](std::wstring part,std::wstring ordinal,std::wstring state) {
        std::array<std::wstring,3> words{part,ordinal,state};
        PackageRequest cmd;
        int i=0;
        ensure(cmd.consume(L"--r5-set-item",[&]{return words.at(i++);}),"set-item parse");
        return cmd;
    };
    auto request=parse(L"02",L"3",L"0");
    ensure(request.part==2 && request.ordinal==3 && request.value==0 && request.pinned_edit(),"parse exact item");
    for(auto bad:{L"",L"0",L"-1",L"2147483648",L" 2",L"1e2"})
        rejects([&]{parse(L"2",bad,L"0");},"bad ordinal");
    for(auto bad:{L"",L"00",L"3",L"-1",L"1 "})
        rejects([&]{parse(L"2",L"2",bad);},"bad state");
    rejects([&]{request.consume(L"--r5-reset-part",[]{return std::wstring(L"3");});},"mixed edit");
    ensure(stop_token_valid(L"0123456789abcdef0123456789abcdef"),"valid signal");
    for(auto bad:{L"",L"0123456789abcdef",L"0123456789ABCDEF0123456789abcdef",
                  L"0123456789abcdef0123456789abcdef0",L"0123456789abcde/0123456789abcdef"})
        ensure(!stop_token_valid(bad),"unsafe signal token");
    ensure(preferred_scale(1.6,1.3,1.43)==1.6 && preferred_scale(0,1.3,1.43)==1.3 &&
           preferred_scale(0,0,1.43)==1.43 && preferred_scale(0,0,0)==1.,"scale priority");
    Temp temp;auto file=temp.dir/"config.json";
    atomic_write(file,R"({"default_scale":1.25,"unrelated":"leave alone"})");
    auto saved=load_config(file);
    ensure(saved.default_scale==1.25,"config scale");
    save_config(file,saved);
    std::ifstream in(file);
    auto roundtrip=Json::parse(in);
    ensure(roundtrip["default_scale"]==1.25 && roundtrip["unrelated"]=="leave alone","config preservation");
    in.close();
    for(auto bad:{"0","-1","5","true","null","\"1.2\""}) {
        atomic_write(file,std::string("{\"default_scale\":")+bad+"}");
        rejects([&]{load_config(file);},"invalid scale");
    }
    ensure(ushi_mood({},false,false)==UshiMood::happy &&
           ushi_mood({Cue::marked},false,false)==UshiMood::celebrate &&
           ushi_mood({},true,false)==UshiMood::dozy &&
           ushi_mood({Cue::none,0,true},false,false)==UshiMood::teleport &&
           ushi_mood({},true,true)==UshiMood::celebrate,"ox state selection");
}

void edits(bool sqlite) {
    Temp temp;
    auto map=temp.dir/"atlas.gmap",manifest=temp.dir/"series.json";
    gt::build_map(map,1,2.,[](unsigned){return synth::terrain(400,340,12);});
    auto digest=detail::file_sha256(map);
    const auto bv="BV1BMgj6MEz4";
    Json parts=Json::array();
    for(int n:{2,9}) {
        auto file=std::to_string(n)+".groute";
        parts.push_back({{"part",n},{"title","校准"},{"role","main"},{"route",file}});
        Json items=Json::array();
        for(auto id:{"same","second"}) items.push_back({{"id",id},{"x",180},{"y",120},{"kind","chest"},
            {"t",7.25},{"hint","sample"},{"thumbnail",""},{"layer",0},{"segment",1}});
        Json route={{"format_version",1},{"map","atlas.gmap"},{"map_sha256",digest},
            {"series",{{"bvid",bv},{"part",n}}},{"points",items},{"waypoints",Json::array()}};
        zip(temp.dir/file,route.dump());
    }
    Json meta={{"format_version",1},{"bvid",bv},{"title","series"},{"parts",parts},
        {"default_scale",1.43},{"auto_mark_allowed",true},{"review_status","unreviewed"}};
    atomic_write(manifest,meta.dump());
    PackageRequest r;r.route=manifest;
    auto local=temp.dir/"progress";
    resolve_package(r,temp.dir,local,false);
    gt_map_info mapinfo{};
    auto s=open_catalog(r,mapinfo);
    ensure(!s.auto_mark_allowed && !s.review_opt_in && s.default_scale==1.43,"unreviewed policy");
    auto get=[&](int part) {
        auto ask=r;ask.action=CatalogAction::list;ask.part=part;
        return Json::parse(catalog_command(ask,s,sqlite));
    };
    auto first=get(2);
    ensure(first["items"][1]["time"]==7.25 && !first["items"][1]["has_thumbnail"].get<bool>(),
           "missing thumbnail/time metadata");
    auto c=r;c.part=2;c.action=CatalogAction::item;c.ordinal=2;c.value=1;
    rejects([&]{catalog_command(c,s,sqlite);},"unpinned item write");
    c.expected_route=get(9)["route_key"];
    rejects([&]{catalog_command(c,s,sqlite);},"wrong route key");
    c.expected_route=first["route_key"];c.ordinal=3;
    rejects([&]{catalog_command(c,s,sqlite);},"invalid route ordinal");
    ensure(!fs::exists(local),"error path wrote progress");
    c.ordinal=2;
    auto reply=Json::parse(catalog_command(c,s,sqlite));
    ensure(reply["parts"][0]["completed"]==1 && get(2)["items"][0]["status"]==0 &&
           get(2)["items"][1]["status"]==1 && get(9)["items"][1]["status"]==0,"item isolation");
    c.value=0;catalog_command(c,s,sqlite);
    ensure(get(2)["items"][1]["status"]==0,"point reset");
    c.value=2;catalog_command(c,s,sqlite);
    ensure(get(2)["items"][1]["status"]==2,"point skip");
    auto c9=c;c9.expected_route=get(9)["route_key"];c9.part=9;c9.value=1;
    catalog_command(c9,s,sqlite);
    c.action=CatalogAction::reset;
    auto reset=Json::parse(catalog_command(c,s,sqlite));
    ensure(reset["parts"][0]["skipped"]==0 && get(2)["items"][1]["status"]==0 &&
           get(9)["items"][1]["status"]==1,"part reset isolation");
    auto stable=catalog_command(c,s,sqlite);
    ensure(stable==catalog_command(c,s,sqlite),"idempotence");
    Progress stale(r.progress,c.expected_route,sqlite),fresh(r.progress,c.expected_route,sqlite);
    fresh.set("same",1);
    rejects([&]{stale.set("same",2,true);},"stale item overwrite");
    ensure(get(2)["items"][0]["status"]==1,"stale guard damaged DB");
    meta["review_status"]="reviewed";atomic_write(manifest,meta.dump());
    ensure(load_series(manifest).review_opt_in,"explicit opt-in");
    meta["auto_mark_allowed"]=false;atomic_write(manifest,meta.dump());
    ensure(!load_series(manifest).auto_mark_allowed,"explicit opt-out");
    meta["default_scale"]="1.43";atomic_write(manifest,meta.dump());
    rejects([&]{load_series(manifest);},"non-numeric series scale");
    std::cout<<fresh.backend()<<" pinned per-item and part reset, stale write, isolation OK\n";
}
}
int main() try {
    parse_and_preferences();
    edits(true);edits(false);
    std::cout<<"R5 input safety, user preferences, mood states and route policy passed\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
