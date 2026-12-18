#include "storage/catalog.hpp"
#include "storage/sha256.hpp"
#include "overlay/hud_model.hpp"
#include "tests/synthetic.hpp"
#include <nlohmann/json.hpp>
#include "zip_fixture.hpp"
#include <iostream>
using namespace tg;
namespace {
using Json=nlohmann::json;
constexpr auto real="BV1BMgj6MEz4";
constexpr auto atlas="snezhnaya_7_0.gmap";
Json page(int n,Json route) {
    return {{"part",n},{"title","雪中的小径"},{"role","main"},{"route",route}};
}
Json point(std::string id,int number=0) {
    Json p={{"id",id},{"hint","绕到树后。"},{"kind","chest"},{"label",91},
        {"thumbnail",""},{"x",209},{"y",144},{"layer",0},{"segment",0},{"t",2}};
    if(number) {p["seq"]=number;p["reviewed"]=true;}
    return p;
}
Json archive(int part,std::string digest,std::string name=atlas) {
    return {{"format_version",1},{"series",{{"bvid",real},{"part",part}}},
        {"map",name},{"map_sha256",digest},{"waypoints",Json::array()},
        {"points",Json::array({point("a"),point("b",33)})}};
}
void arguments() {
    for(auto invalid:{L"",L"+2",L"-3",L"2.0",L"2 ",L"2147483648",L"0",L"0000",L"abc"}) {
        PackageRequest r;
        rejects([&]{r.consume(L"--part",[&]{return std::wstring(invalid);});},"invalid P number");
    }
    auto two=[]{return std::wstring(L"02");};
    PackageRequest r;
    ensure(r.consume(L"--part",two) && r.part==2,"positive P with leading zero");
    rejects([&]{r.consume(L"--part",two);},"duplicate --part");
    rejects([&]{r.consume(L"--r4-status",two);},"conflicting --part");
    PackageRequest status;
    ensure(status.consume(L"--r4-status",two) && status.query(),"read-only status");
    rejects([&]{status.consume(L"--r4-mark-part",two);},"multiple commands");
    PackageRequest complete;
    ensure(complete.consume(L"--r4-mark-part",two) && complete.part==2 && !complete.query(),"bulk command");
    rejects([&]{complete.consume(L"--expect-route",two);},"short key");
    ensure(complete.consume(L"--expect-route",[]{return std::wstring(64,L'a');}) &&
           complete.expected_route==std::string(64,'a'),"exact SHA key");
    PackageRequest list;
    ensure(list.consume(L"--r4-list-part",two) && list.part==2 && list.query(),"list command");
}
struct Fixture {
    Temp t;
    fs::path root=t.dir/fs::path(u8"便携 程序"),local=t.dir/fs::path(u8"本地 进度");
    fs::path dir=root/"data"/"snezhnaya_7_0",doc=dir/"series.json",map=dir/atlas;
    std::string sha;
    Json manifest;
    Fixture() {
        fs::create_directories(root/"demo");
        atomic_write(root/"demo"/"series.json","{}");
    }
    void prepare() {
        fs::create_directories(dir);
        gt::build_map(map,1,1.,[](unsigned){return synth::terrain(450,320,88);});
        sha=detail::file_sha256(map);
        zip(dir/"second.groute",archive(2,sha).dump());
        zip(dir/"ninth.groute",archive(9,sha).dump());
        zip(dir/"last.groute",archive(29,sha).dump());
        manifest={{"format_version",1},{"bvid",real},{"map",atlas},{"map_sha256",sha},
                  {"title","测试，非真实游戏数据"},{"parts",Json::array({
                    page(2,"second.groute"),page(5,nullptr),page(9,"ninth.groute"),page(29,"last.groute")})}};
        save();
    }
    void save(){atomic_write(doc,manifest.dump());}
    Series open(PackageRequest &r) {
        resolve_package(r,root,local);gt_map_info info{};
        return open_catalog(r,info);
    }
    void bad() {
        PackageRequest r;
        rejects([&]{(void)open(r);},"bad data accepted");
        ensure(!r.demo,"corrupt official package downgraded to demo");
    }
};
void selection() {
    Fixture f;
    PackageRequest automatic;
    resolve_package(automatic,f.root,f.local);
    ensure(automatic.demo && automatic.route==f.root/"demo"/"series.json" &&
           automatic.progress==f.local/"demo-progress.sqlite","explicit demo isolation");
    PackageRequest d;d.demo=true;d.progress=f.local/"progress.sqlite";
    resolve_package(d,f.root,f.local);
    ensure(d.progress==automatic.progress,"demo accepted live DB override");
    PackageRequest force;force.part=2;
    rejects([&]{resolve_package(force,f.root,f.local);},"explicit P downgraded");
    PackageRequest alias;alias.route=f.root/"demo"/"series.json";
    rejects([&]{resolve_package(alias,f.root,f.local);},"demo route treated as real");
    PackageRequest mixed;mixed.demo=true;mixed.route=f.doc;
    rejects([&]{resolve_package(mixed,f.root,f.local);},"mixed package scope");
    PackageRequest implicit;implicit.action=CatalogAction::complete;implicit.part=2;
    rejects([&]{resolve_package(implicit,f.root,f.local);},"implicit mutation");
    fs::create_directories(f.dir);
    atomic_write(f.dir/"partial.groute","partial");
    f.bad();
    atomic_write(f.doc,"{");
    f.bad();
    f.prepare();
    PackageRequest selected;selected.part=9;
    auto data=f.open(selected);
    ensure(!selected.demo && selected.bundled_real && data.requested==2 && data.parts[2].number==9,
           "direct selection uses sparse P number, not index");
    ensure(!fs::exists(f.local),"resolution wrote progress");
    for(int missing:{5,8,31}) {
        PackageRequest r;r.part=missing;
        rejects([&]{(void)f.open(r);},"missing or metadata-only P launch");
    }
    PackageRequest conflict;conflict.route=f.dir/"second.groute";conflict.part=9;
    rejects([&]{(void)f.open(conflict);},"explicit .groute/part conflict");
    auto saved=f.manifest;
    f.manifest["map"]="../escape.gmap";f.save();f.bad();
    f.manifest["map"]="CON.gmap";f.save();f.bad();
    f.manifest=saved;f.manifest["map_sha256"]=std::string(64,'1');f.save();f.bad();
    f.manifest=saved;f.manifest["parts"]=Json::array({page(2,nullptr)});f.save();f.bad();
    PackageRequest metadata;metadata.action=CatalogAction::status;
    auto meta=f.open(metadata);
    auto status=Json::parse(catalog_command(metadata,meta));
    ensure(status["current"]==0 && !status["parts"][0]["available"].get<bool>() &&
           status["parts"][0]["total"]==0,"metadata appeared completed");
    f.manifest["bvid"]="BV1xx0000000";f.save();f.bad();
    f.manifest=saved;f.manifest.erase("map");f.manifest.erase("map_sha256");f.save();
    zip(f.dir/"second.groute",archive(2,f.sha,"renamed.gmap").dump());
    PackageRequest renamed;renamed.part=2;
    auto exact=f.open(renamed);
    ensure(exact.parts[0].available() && renamed.map==f.map,"hash-proven fallback map");
    zip(f.dir/"second.groute",archive(2,"","renamed.gmap").dump());
    PackageRequest nohash;nohash.part=2;
    rejects([&]{(void)f.open(nohash);},"hashless rename accepted");
    atomic_write(f.dir/"second.groute","corrupt");
    PackageRequest broken;broken.part=2;
    rejects([&]{(void)f.open(broken);},"unavailable route silently switched P");
    PackageRequest wrongdb;wrongdb.progress=f.local/"demo-progress.sqlite";
    rejects([&]{(void)f.open(wrongdb);},"unsafe live override");
    ensure(!fs::exists(f.local),"failure path mutated local state");
}
void commands(bool sql) {
    Fixture f;f.prepare();
    PackageRequest r;r.action=CatalogAction::status;
    auto s=f.open(r);
    auto payload=[&](CatalogAction action,int part=0) {
        auto copy=r;copy.action=action;copy.part=part;
        return Json::parse(catalog_command(copy,s,sql));
    };
    auto report=payload(CatalogAction::status);
    ensure(report["version"]==1 && report["demo"]==false && report["current"]==2 &&
           report["parts"].size()==4 && report["parts"][0]["remaining"]==2,"first catalog status");
    auto items=payload(CatalogAction::list,2)["items"];
    ensure(items.size()==2 && items[0]["sequence"]==0 && items[0]["label"]=="91" &&
           items[1]["sequence"]==33 && items[1]["state"]=="pending","candidate vs reviewed identities");
    rejects([&]{(void)payload(CatalogAction::complete,5);},"marked metadata");
    rejects([&]{(void)payload(CatalogAction::list,3);},"list missing P");
    auto bound=r;bound.action=CatalogAction::complete;bound.part=2;
    bound.expected_route=report["parts"][2]["route_key"].get<std::string>();
    rejects([&]{catalog_command(bound,s,sql);},"bulk allowed wrong route after replacement");
    ensure(!fs::exists(f.local),"query or rejected key created progress on fresh profile");
    {
        SeriesNavigation nav(s,r.progress,sql);
        ensure(nav.mark(2,0) && nav.select(2) && nav.mark(1,5),"make one skip and one completion");
        nav.remember();
        auto now=payload(CatalogAction::list,2);
        ensure(now["items"][0]["state"]=="skipped" && now["items"][0]["status"]==2,"read current WAL");
        auto live=payload(CatalogAction::status);
        ensure(live["current"]==9 && live["parts"][0]["skipped"]==1 &&
               live["parts"][0]["remaining"]==2 && live["parts"][2]["completed"]==1,"skip semantics");
    }
    PackageRequest direct;direct.part=29;
    auto chosen=f.open(direct);
    {
        SeriesNavigation nav(chosen,r.progress,sql,false,Progress::Access::read_only);
        ensure(nav.part().number==29,"saved cursor overrode --part");
        rejects([&]{nav.mark(1,10);},"read-only write");
        rejects([&]{nav.bulk(0,true);},"read-only bulk write");
        rejects([&]{nav.remember();},"read-only cursor write");
    }
    auto file=r.progress;if(!sql) file+=".vault3.json";
    auto hash=detail::file_sha256(file);
    (void)payload(CatalogAction::status);(void)payload(CatalogAction::list,29);
    ensure(hash==detail::file_sha256(file),"query rewrote database");
    bound.expected_route=report["parts"][0]["route_key"].get<std::string>();
    auto done=Json::parse(catalog_command(bound,s,sql));
    ensure(done["parts"][0]["remaining"]==0 && done["parts"][0]["completed"]==2 &&
           done["parts"][0]["skipped"]==0 && done["parts"][2]["completed"]==1 &&
           done["parts"][3]["completed"]==0 && done["current"]==9,"bulk affected another P or cursor");
    ensure(payload(CatalogAction::status)==done && payload(CatalogAction::complete,2)==done,"idempotence");
    auto fresh=bound;fresh.progress=f.local/"unused.db";
    auto advance=Json::parse(catalog_command(fresh,s,sql));
    ensure(advance["current"]==9,"completion response did not advance fresh profile");
    SeriesNavigation actual(s,r.progress,sql);
    hud::Board groups(actual);
    ensure(groups.totals==std::array<int,4>{1,1,1,1} && groups.order[0]==0 && groups.order[1]==2 &&
           groups.order[2]==3 && groups.order[3]==1,"HUD stage grouping");
    Progress stale(r.progress,s.parts[3].progress_key,sql);
    Progress newer(r.progress,s.parts[3].progress_key,sql);
    newer.set("a",2);
    rejects([&]{stale.replace({"a","b"},1);},"stale bulk overwrite");
    ensure(payload(CatalogAction::list,29)["items"][0]["state"]=="skipped","stale edit lost a skip");
    std::cout<<actual.backend()<<" R4 status, per-P reads, stale guards and bulk restart passed\n";
}
void hud_checks() {
    PreviewTime clock;
    ensure(!clock.update(1,false) && !clock.update(20,false) && !clock.update(100,true) &&
           !clock.update(102,true) && !clock.update(103,false) && !clock.update(200,true) &&
           !clock.update(202.99,true) && clock.update(203,true),"preview does not measure 5 foreground seconds");
    hud::Chevrons arrows;
    for(int i=0;i<10;++i) arrows.add(i+1,{-95.+19*i,0},{-76.+19*i,0},100);
    ensure(arrows.count>1 && arrows.count<=8,"arrow budget or short edge handling");
    for(int i=0;i<arrows.count;++i) {
        auto a=arrows.values[i];
        ensure(a.tip.x>a.first.x && a.tip.x>a.second.x && std::abs(a.tip.x)<92 &&
               std::abs(a.tip.x)>=14,"bad direction or minimap clipping");
    }
    for(int i=0;i<100;++i) arrows.add(i+1,{-100,0},{100,0},100);
    ensure(arrows.count==8,"chevron cap");
    for(int i=1;i<10;++i) for(int j=1;j<i;++j)
        ensure(hud::tone(Kind(i))!=hud::tone(Kind(j)),"duplicate category color");
}
}
int main() try {
    arguments();selection();commands(true);commands(false);hud_checks();
    std::cout<<"R4 launch, map identity, sparse P, read-only commands, HUD model and preview passed\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
