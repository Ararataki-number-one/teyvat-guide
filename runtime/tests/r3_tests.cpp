#include "app/series_navigation.hpp"
#include "storage/config.hpp"
#include "storage/sha256.hpp"
#include "overlay/theme.hpp"
#include <nlohmann/json.hpp>
#include "zip_fixture.hpp"
#include <iostream>
using namespace tg;
namespace {
using Json=nlohmann::json;
constexpr auto mapsha="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr auto bv="BV1BMgj6MEz4";
Json point(std::string id,int x,std::string kind="chest",int seq=0) {
    Json p={{"id",id},{"kind",kind},{"x",x},{"y",60},{"layer",0},{"segment",0},
            {"t",1},{"hint","test"},{"thumbnail",""}};
    if(seq) {p["collection_id"]=seq;p["reviewed"]=true;}
    return p;
}
Json pack(Json points,int part=1) {
    return {{"format_version",1},{"map","atlas.gmap"},{"map_sha256",mapsha},
            {"series",{{"bvid",bv},{"part",part}}},{"waypoints",Json::array()},{"points",points}};
}
Series verify(const fs::path &dir) {
    auto s=load_series(dir/"part.groute");
    s.verify(dir/"atlas.gmap",{1024,512,2,4,1.});
    return s;
}
void prepare(Temp &t,const Json &items) {
    std::ofstream(t.dir/"atlas.gmap",std::ios::binary)<<"abc";
    zip(t.dir/"part.groute",pack(items).dump());
    zip(t.dir/"second.groute",pack(Json::array({point("a",50)}),2).dump());
}
Json backup_json(const fs::path &p) {
    std::ifstream in(p,std::ios::binary);return Json::parse(in);
}
void resign(Json &j) {
    detail::Sha256 hash;
    auto payload=j.at("payload").dump();
    hash.update({reinterpret_cast<const unsigned char*>(payload.data()),payload.size()});
    j["sha256"]=hash.finish();
}
void backup(bool sqlite) {
    Temp t;
    prepare(t,Json::array({point("a",50),point("b",90,"oculus",11),point("c",240)}));
    auto series=verify(t.dir);
    auto file=t.dir/"backup.json",bad=t.dir/"bad.json",existing=t.dir/"local.db";
    {
        SeriesNavigation nav(series,t.dir/"source.db",sqlite);
        ensure(nav.mark(1,100) && nav.mark(2,101) && nav.select(1) && nav.mark(2,102),
               "source edits");
        ensure(nav.backup(file)==2,"all verified parts exported");
    }
    auto valid=backup_json(file);
    ensure(valid["payload"]["parts"][0]["points"][1]["seq"]==11,"reviewed number");
    ensure(valid["sha256"].get<std::string>().size()==64,"SHA-256");
    {
        SeriesNavigation nav(series,existing,sqlite);
        ensure(nav.mark(2,100),"local skipped");
        auto reject=[&] {
            rejects([&]{nav.restore(bad);},"invalid backup accepted");
            ensure(nav.at(0)->state(0)==2 && nav.at(0)->state(1)==0 && !nav.at(1)->state(0),
                   "failed restore changed progress");
        };
        atomic_write(bad,"{");reject();
        rejects([&]{nav.backup(bad);},"backup overwrote unrelated data");
        ensure(fs::file_size(bad)==1,"corrupt file changed");
        nav.backup(t.dir/"current.json");nav.backup(t.dir/"current.json");
        auto j=valid;
        j["payload"]["parts"][1]["points"][0]["state"]=1;
        atomic_write(bad,j.dump());reject();
        atomic_write(bad,"{\"sha256\":\"fake\","+valid.dump().substr(1));reject();
        j=valid;j["payload"]["parts"][1]["bvid"]="BV1BMgj6MEz5";
        resign(j);atomic_write(bad,j.dump());reject();
        j=valid;j["payload"]["parts"][1]["points"][0]["kind"]="button";
        resign(j);atomic_write(bad,j.dump());reject();
        j=valid;j["payload"]["parts"][1]["points"][0]["x"]=68;
        resign(j);atomic_write(bad,j.dump());reject();
        j=valid;j["payload"]["parts"][0]["points"][1]["id"]="a";
        resign(j);atomic_write(bad,j.dump());reject();
        j=valid;j["payload"]["parts"][0]["points"][1]["state"]=3;
        resign(j);atomic_write(bad,j.dump());reject();
        auto r=nav.restore(file);
        ensure(r.applied()==2 && r.conflicts==1 && r.exact==2 && !nav.can_undo(101),
               "merge or undo invalidation wrong");
        ensure(nav.at(0)->state(0)==2 && nav.at(0)->state(1)==2 && nav.at(1)->state(0)==2,
               "merge conflict lost a skip");
        ensure(completion_rate(nav.navigation())==0 &&
               category_label(nav.navigation(),std::size_t(Kind::oculus))==L"神瞳  0 / 1",
               "pending/skip badges");
        auto again=nav.restore(file);
        ensure(again.applied()==0 && again.conflicts==1 && again.existing==2,"repeat restore");
        rejects([&]{nav.backup(t.dir);},"failed atomic replacement not reported");
        ensure(fs::is_directory(t.dir),"directory destroyed");
    }
    SeriesNavigation loaded(series,existing,sqlite);
    ensure(loaded.at(0)->skipped()==2 && loaded.at(1)->skipped()==1,"restart after import");
    auto x=t.dir/"concurrent";
    SeriesNavigation concurrent(series,x,sqlite);
    Progress later(x,series.parts[1].progress_key,sqlite);
    later.set("a",1);
    rejects([&]{concurrent.restore(file);},"stale reader overwrote writer");
    if(!sqlite) {
        ensure(concurrent.select(1),"select stale fallback");
        rejects([&]{concurrent.mark(2,150);},"stale fallback mark lost external change");
    }
    SeriesNavigation latest(series,x,sqlite);
    ensure(!latest.at(0)->state(0) && latest.at(1)->state(0)==1,
           "transaction did not roll back first part");
    std::cout<<loaded.backend()<<": backup SHA, corrupt/truncated data, merge, concurrent rollback passed\n";
}
void upgrade(bool sqlite) {
    Temp t;
    Json original=Json::array({
        point("same",25),point("num",65,"button",7),point("old",110,"mora"),
        point("boundary",150),point("far",200),point("changed",235),point("layer",275),
        point("realm",315),point("cluster",350),point("p0001",410),point("duplicate",500,"chest",8),
        point("one",600,"blueprint"),point("two",604,"blueprint"),point("rev",700,"chest",17)});
    prepare(t,original);
    auto old=verify(t.dir);auto db=t.dir/"progress.sqlite";auto file=t.dir/"old.json";
    if(!sqlite) {
        auto legacy=db;legacy+="."+old.parts[1].progress_key+".json";
        atomic_write(legacy,R"({"format_version":1,"states":{"a":2}})");
        SeriesNavigation old_state(old,db,false);
        ensure(old_state.at(1)->state(0)==2 && old_state.bulk(1,false),"read R2 fallback");
        ensure(backup_json(legacy)["states"]["a"]==2,"legacy data overwritten");
    }
    {
        SeriesNavigation first(old,db,sqlite);
        for(int i=0;i<int(original.size());++i)
            ensure(first.mark(i==1?2:1,10+i),"old state fixture");
        ensure(first.at(1)->state(0)==0,"same ID different part leaked");
        first.backup(file);
    }
    auto on_other=point("layer",275);on_other["layer"]=1;
    auto shadow=point("realm",315);shadow["realm"]="shadow_realm";shadow["realm_index"]=1;
    Json revised=Json::array({
        point("same",29),point("newnum",105,"button",7),point("new",124,"mora"),
        point("at15",165),point("far",490),point("changed",235,"mora"),on_other,
        shadow,point("candidate",348),point("candidate2",353),point("p0001",460),
        point("duplicateA",500,"chest",8),point("duplicateB",530,"chest",8),
        point("two_into_one",601,"blueprint"),point("rev",700,"chest",18)});
    zip(t.dir/"part.groute",pack(revised).dump());
    auto newer=verify(t.dir);
    {
        SeriesNavigation next(newer,db,sqlite);
        auto r=next.migration();
        ensure(r.versions==1 && r.exact==1 && r.sequence==1 && r.nearby==1 && r.conflicts>=7,
               "version match priority or conflict count");
        ensure(next.at(0)->state(0)==1 && next.at(0)->state(1)==2 && next.at(0)->state(2)==1,
               "three supported migrations");
        for(int i=3;i<int(revised.size());++i) ensure(!next.at(0)->state(i),"unsafe migration");
        ensure(!next.at(1)->state(0),"migration crossed parts");
        ensure(next.bulk(0,false),"reset version");
    }
    {
        SeriesNavigation reopen(newer,db,sqlite);
        ensure(reopen.migration().versions==0 && !reopen.at(0)->completed() && !reopen.at(0)->skipped(),
               "repeated migration resurrected cleared data");
        auto r=reopen.restore(file);
        ensure(r.exact==1 && r.sequence==1 && r.nearby==1 && r.conflicts>=7,
               "backup from old version");
    }
    SeriesNavigation previous(old,db,sqlite);
    ensure(previous.at(0)->completed()==int(original.size())-1 && previous.at(0)->skipped()==1,
           "old data destroyed");
    auto invalid=original;
    invalid[0]["collection_id"]=false;
    zip(t.dir/"part.groute",pack(invalid).dump());
    rejects([&]{(void)load_route(t.dir/"part.groute");},"boolean reviewed number");
    invalid[0]["collection_id"]=3;invalid[0]["reviewed"]=false;invalid[0]["label"]=3;
    zip(t.dir/"part.groute",pack(invalid).dump());
    ensure(load_route(t.dir/"part.groute").points.front().seq==0,"unreviewed OCR became a trusted identity");
    invalid[0]["collection_id"]=3;invalid[0]["seq"]=9;
    zip(t.dir/"part.groute",pack(invalid).dump());
    rejects([&]{(void)load_route(t.dir/"part.groute");},"ambiguous number alias");
    std::cout<<previous.backend()<<": exact ID, reviewed seq, mutual <15 px, conflict/ambiguity, restart passed\n";
}
void config() {
    Temp t;auto cfg=t.dir/"config.json";
    auto live=t.dir/"progress.sqlite";
    atomic_write(live,"unchanged");
    auto demo=demo_files(t.dir,t.dir,{},{});
    ensure(demo.route==t.dir/"demo"/"series.json" && demo.progress==t.dir/"demo-progress.sqlite","demo path");
    rejects([&]{(void)demo_files(t.dir,t.dir,live,{});},"--demo import");
    rejects([&]{(void)demo_files(t.dir,t.dir,{},live);},"--demo export");
    ensure(fs::file_size(live)==9 && !fs::exists(demo.progress),"demo opened live database");
    auto c=load_config(cfg);
    ensure(c.route.empty() && c.mode==AutoMarkMode::off && !c.minimal,"safe defaults");
    atomic_write(cfg,R"({"custom":5,"route":"data/series.json","roi":"25,15,240,240","auto_mark_mode":"core"})");
    c=load_config(cfg);
    ensure(c.mode==AutoMarkMode::core && c.route==t.dir/"data"/"series.json" &&
           c.boxes.map==Rect{25,15,240,240},"config relative path/ROI");
    c.minimal=true;c.mode=AutoMarkMode::all;c.map=t.dir/"image.gmap";c.boxes.loot={20,30,90,100};
    save_config(cfg,c);
    auto b=load_config(cfg);auto j=backup_json(cfg);
    ensure(b.minimal && b.mode==AutoMarkMode::all && b.boxes==c.boxes && b.map==c.map &&
           j.at("custom")==5 && j.at("map")=="image.gmap","roundtrip / unknown config fields");
    for(auto name:{"off","core","all"}) ensure(name==std::string(mode_name(parse_mode(name))),"mode");
    for(auto raw:{"{",R"({"theme":"bad"})",R"({"auto_mark_mode":"unsafe"})",
                  R"({"theme":"minimal","theme":"itto"})",R"({"roi":"0,0,100,80"})"}) {
        atomic_write(cfg,raw);rejects([&]{(void)load_config(cfg);},"invalid config accepted");
    }
}
void temporal() {
    for(auto k:{Kind::oculus,Kind::chest,Kind::investigate,Kind::button,Kind::blueprint,Kind::wingdrop,
                Kind::mora,Kind::spincrystal,Kind::other,Kind::unknown}) {
        bool common=k==Kind::oculus || k==Kind::chest || k==Kind::investigate;
        for(auto mode:{AutoMarkMode::off,AutoMarkMode::core,AutoMarkMode::all}) {
            CaptureIntent gate{1,true,3,mode};
            bool ok=mode==AutoMarkMode::all?k!=Kind::other && k!=Kind::unknown:
                    mode==AutoMarkMode::core && common;
            ensure(gate.wants_aux({1,k,7.})==ok,"capture mode leaked unavailable class");
        }
    }
    Fix f{{120,120,NAN,.82,1,0,0,GT_LOCAL},100};
    f.local_measured=true;ensure(auto_fix(f,100) && !auto_fix(f,100.41),"stale fix");
    f.pose.status=GT_PREDICTED;ensure(!auto_fix(f,100),"prediction armed automatic mark");
    f.pose.status=GT_LOCAL;f.pose.score=.73;ensure(!auto_fix(f,100),"weak fix");
    Target t{1,Kind::button,7.};
    auto frame=std::make_unique<CaptureFrame>();auto &a=*frame;
    a.aux_fresh=true;a.aux_target=1;
    auto paint=[](Byte *p,bool gold=false){
        p[0]=gold?40:235;p[1]=gold?168:235;p[2]=gold?225:235;p[3]=255;
    };
    auto key=[&](int x) {
        a.prompt.bgra.fill(0);
        for(int i=0;i<20;++i) for(int j=0;j<20;++j) {
            paint(a.prompt.at(x+i,10+j));paint(a.prompt.at(x+i+25,10+j));
        }
        for(int i:{6,10}) for(int j:{6,10,14})
            if(i==6 || j<14) std::fill_n(a.prompt.at(x+i,10+j),3,0);
    };
    auto row=[&](int top) {
        for(int i=0;i<22;++i) for(int j=0;j<22;++j) {
            paint(a.loot.at(11+i,top+j),true);
            if(i%5<3) paint(a.loot.at(98+i,top+j));
        }
    };
    for(int k=0;k<6;++k) {
        Detector d;
        a.loot.bgra.fill(0);key(10);a.time=1;
        ensure(d.observe(t,a)<0,"early prompt");
        if(k==1) key(37);
        if(k==2) row(25);
        a.time+=k==3?.01:.125;
        ensure(d.observe(t,a)<0,"second prompt");
        a.prompt.bgra.fill(0);a.time+=.125;
        if(k==4) row(25);
        if(k==5) {
            for(int n=0;n<10;++n) {ensure(d.observe(t,a)<0,"late miss");a.time+=.125;}
        }
        row(119);
        ensure(d.observe(t,a)==(k==0?1:-1),"burst/fast/late/unstable negative or missing positive");
        a.time+=.125;ensure(d.observe(t,a)<0,"duplicate reward");
    }
}
}
int main() try {
    for(bool sql:{true,false}) {backup(sql);upgrade(sql);}
    config();temporal();
    std::cout<<"R3: config, all modes, high-confidence fix, delayed/burst/slot gates OK\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
