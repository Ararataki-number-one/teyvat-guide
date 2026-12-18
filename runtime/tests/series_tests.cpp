#include "storage/series.hpp"
#include "app/series_navigation.hpp"
#include "app/route_index.hpp"
#include "overlay/theme.hpp"
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include "zip_fixture.hpp"

using namespace tg;
namespace {
constexpr auto sha="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr auto bv="BV1BMgj6MEz4";
std::string object(std::string id,std::string kind,int x=60,std::string more={}) {
    return R"({"id":")"+id+R"(","kind":")"+kind+R"(","hint":"提示","thumbnail":"","x":)"
        +std::to_string(x)+R"(,"y":60,"layer":0,"segment":0,"t":0)"+more+"}";
}
std::string archive(int n,std::string points,std::string path="",std::string digest=sha) {
    return R"({"format_version":1,"title":"文本","map":"atlas.gmap","map_sha256":")"+digest+"\","
        +(n>0?R"("series":{"bvid":"BV1BMgj6MEz4","part":)"+std::to_string(n)+"},":"")
        +R"("waypoints":[)"+path+R"(],"points":[)"+points+"]}";
}
std::string line(int n,std::string file) {
    return R"({"part":)"+std::to_string(n)+R"(,"cid":"42187883753","title":"分集","role":"main","route":)"
        +(file.empty()?"null":"\""+file+"\"")+"}";
}
void manifest(const fs::path &path,std::string parts) {
    std::ofstream(path)<<R"({"format_version":1,"bvid":"BV1BMgj6MEz4","title":"测试系列","parts":[)"<<parts<<"]}";
}
Fix fix(double x,double y=60) {return {{x,y,NAN,.86,1,0,0,GT_LOCAL},100};}
void three_part(const fs::path &dir,bool sql) {
    auto map=dir/"atlas.gmap",json=dir/"series.json",db=dir/(sql?"series.sqlite":"fallback");
    std::ofstream(map)<<"abc";
    zip(dir/"a.groute",archive(1,object("a","chest")+","+object("b","oculus")+","+object("c","button")));
    zip(dir/"b.groute",archive(2,object("a","blueprint",240)));
    zip(dir/"c.groute",archive(3,object("a","wingdrop",420)));
    manifest(json,line(3,"c.groute")+","+line(2,"b.groute")+","+line(1,"a.groute")+","+line(4,""));
    auto series=load_series(json);
    series.verify(map,{512,512,2,4,1.});
    {
        SeriesNavigation session(series,db,sql);
        auto &nav=session.navigation();
        ensure(session.current()==0 && !session.at(3) && nav.remaining()==3,"initial sort, metadata");
        ensure(part_status(&nav,false)==L"○ 0/3" && part_status(nullptr,true)==L"待学习",
               "unstarted vs missing labels");
        ensure(!session.at(-1) && !session.at(4) && !session.select(3),"invalid selection");
        ensure(session.suggest(fix(60),100,1.)==-1 && session.suggest(fix(180),100,1.)==-1 &&
               session.suggest(fix(180.01),100,1.)==1,"strict 60 m boundary");
        auto unreliable=fix(240);
        unreliable.pose.status=GT_PREDICTED;
        ensure(session.suggest(unreliable,100,1.)==-1,"prediction cannot propose");
        unreliable.pose.status=GT_LOST;
        ensure(session.suggest(unreliable,100,1.)==-1,"unknown cannot propose");
        unreliable=fix(240);unreliable.pose.score=.74;
        ensure(session.suggest(unreliable,100,1.)==-1,"low confidence");
        unreliable=fix(240);unreliable.pose.layer=1;
        ensure(session.suggest(unreliable,100,1.)==-1 && session.suggest(fix(240),101.049,1.)==1 &&
               session.suggest(fix(240),101.051,1.)==-1,"layer and R16 display age");
        ensure(session.mark(2,100) && nav.remaining()==3 && nav.skipped()==1 && nav.index()==1,"skip is pending");
        ensure(session.mark(1,101) && nav.completed()==1 && nav.remaining()==2,"mark");
        ensure(!session.jump(1) && session.jump(0) && session.mark(1,102) && !nav.skipped(),"revisit skip");
        ensure(nav.counts()[std::size_t(Kind::button)]==1 && nav.counts()[std::size_t(Kind::oculus)]==0,"kind counts");
        ensure(session.select(1) && session.navigation().state(0)==0,"isolate identical IDs");
        ensure(session.undo(105.95) && session.current()==0 && nav.state(0)==2 && nav.index()==0,
               "cross-P undo restores skipped state");
        ensure(session.mark(1,106) && !session.undo(110) && session.mark(2,111),"strict undo deadline");
        ensure(nav.index()==-1 && !nav.cleared() && nav.remaining()==1,"skip not clear with no sequential target");
        ensure(part_status(&nav,false)==L"◆ 剩 1 个" && count_label(nav)==L"剩 1 个  (2/3)","skipped label");
        ensure(session.step(1) && nav.index()==2 && session.mark(1,112) && nav.cleared(),"last skipped jump");
        ensure(part_status(&nav,false)==L"✓ 已清","only truly done displays clear");
        ensure(session.select(2) && session.next_unfinished()==1 && session.bulk(1,true),"cyclic next and bulk");
        ensure(session.at(1)->cleared() && !session.navigation().cleared(),"bulk isolation");
        session.remember();
    }
    {
        SeriesNavigation resume(series,db,sql);
        ensure(resume.current()==2 && resume.at(0)->cleared() && resume.at(1)->cleared(),"resume series");
        ensure(resume.bulk(0,false) && resume.at(0)->remaining()==3 && resume.at(1)->cleared(),"reset one P");
        ensure(resume.select(0) && resume.jump(2) && resume.mark(1,120) && resume.navigation().index()==0,
               "jump forward then wrap");
        ensure(resume.jump(1),"save jump");
        resume.remember();
    }
    SeriesNavigation reopen(series,db,sql);
    ensure(reopen.current()==0 && reopen.navigation().index()==1,"persist jump");
    auto picked=load_series(dir/"b.groute");
    picked.verify(map,{512,512,2,4,1.});
    SeriesNavigation explicit_part(picked,db,sql);
    ensure(explicit_part.current()==1 && explicit_part.navigation().cleared(),"explicit file wins cursor");
    // Map hash cannot be inferred solely by matching a filename.
    zip(dir/"b.groute",archive(2,object("a","blueprint",240),"",""));
    auto unhashed=load_series(json);
    unhashed.verify(map,{512,512,2,4,1.});
    SeriesNavigation fallback(unhashed,db,sql);
    ensure(fallback.at(1) && fallback.at(1)->remaining()==1 && fallback.suggest(fix(240),100,1.)==-1,
           "hashless route manual only and new version independent");
    std::cout<<reopen.backend()<<": three-P switch, cursor, reset, skip, counts, undo OK\n";
}
void metadata_and_wire(const fs::path &dir) {
    auto sidecar=dir/"series.json",a=dir/"a.groute",b=dir/"b.groute",other=dir/"orphan.groute";
    zip(a,archive(1,object("a","chest")));zip(b,archive(2,object("a","chest")));
    zip(other,archive(0,object("a","oculus")));
    ensure(load_series(a).parts.size()==2 && load_series(other).parts.size()==1,"bound discovery");
    std::string points;
    for(std::size_t k=1;k<kind_names.size();++k) {
        if(!points.empty()) points+=",";
        points+=object("p"+std::to_string(k),std::string(kind_names[k]),65,
                       R"(,"realm":"shadow_realm","realm_index":5)");
    }
    zip(a,archive(1,points));
    auto r=load_route(a);
    ensure(r.bvid==bv && r.points.size()==9 && r.points.front().realm_index==5,"R2 fields");
    for(auto val:{R"(,"realm":"invalid")",R"(,"realm_index":1)",R"(,"realm":"shadow_realm","realm_index":6)"}) {
        zip(a,archive(1,object("a","mora",40,val)));
        rejects([&]{(void)load_route(a);},"invalid realm");
    }
    zip(a,archive(1,points));
    for(auto invalid:{line(1,"../a.groute"),line(1,"x:a.groute"),line(1,"CON.groute"),
                      line(1,"a.groute")+","+line(1,"b.groute"),line(1,"a.groute")+","+line(2,"A.groute"),
                      line(2,"a.groute")}) {
        manifest(sidecar,invalid);
        rejects([&]{(void)load_series(sidecar);},"unsafe linkage");
    }
    std::string all;
    for(int i=1;i<=31;++i) all+=(i>1?",":"")+line(i,"");
    manifest(sidecar,all);
    auto meta=load_series(sidecar);
    ensure(meta.parts.size()==31 && meta.first_route()==-1,"metadata-only not done");
    manifest(sidecar,line(1,"a.groute")+","+line(2,"absent.groute"));
    auto partial=load_series(sidecar);
    ensure(!partial.parts[1].route && !partial.parts[1].metadata_only() &&
           !partial.parts[1].reason.empty(),"missing archive stays visible as unavailable");
    std::vector<Waypoint> waypoints{{1,1,0,0,0},{7,7,1,0,0,Realm::shadow_realm,1}};
    std::vector<Point> targets(1);targets[0].x=targets[0].y=4;
    RouteIndex index(waypoints,targets);
    ensure(!index.slice(0,fix(4,4).pose,50).edge_count,"no edges through realm transitions");
}
}
int main() try {
    Temp a,b;three_part(a.dir,true);three_part(a.dir,false);metadata_and_wire(b.dir);
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; }

