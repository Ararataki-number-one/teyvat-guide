#include "route.hpp"
#include "progress.hpp"
#include "sha256.hpp"
#include "../app/navigation.hpp"
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

#include "../tests/zip_fixture.hpp"
int main() {
    try {
        Temp w;
        const auto mp=w.dir/"atlas.gmap";
        std::ofstream(mp,std::ios::binary)<<"abc";
        const auto path=w.dir/"fixture.groute";
        zip(path,R"({"format_version":1,"map":"atlas.gmap","map_sha256":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","waypoints":[{"x":5,"y":6,"layer":1,"segment":0,"t":0}],"points":[{"id":"p0001","kind":"chest","hint":"提示","thumbnail":"","x":7,"y":8,"layer":1,"segment":0,"t":1}]})");
        auto route=tg::load_route(path);
        ensure(route.map=="atlas.gmap" && route.points.size()==1 && route.waypoints.size()==1,"route decoded wrong");
        ensure(route.key.size()==64 && route.read_thumb("").empty(),"route metadata wrong");
        tg::validate_map(route,mp,gt_map_info{64,64,2,4,1.0});
        rejects([&]{tg::validate_map(route,mp,gt_map_info{64,64,1,4,1.0});},"wrong layer accepted");
        std::ofstream(mp,std::ios::binary|std::ios::trunc)<<"abd";
        rejects([&]{tg::validate_map(route,mp,gt_map_info{64,64,2,4,1.0});},"wrong SHA accepted");
        zip(w.dir/"invalid.groute",R"({"format_version":1,"map":"atlas.gmap","waypoints":[],"points":[],"format_version":1})");
        rejects([&]{(void)tg::load_route(w.dir/"invalid.groute");},"duplicate key accepted");
        zip(w.dir/"other.groute",R"({"format_version":1,"map":"atlas.gmap","waypoints":[],"points":[]})");
        auto other=tg::load_route(w.dir/"other.groute");
        const auto db=w.dir/"progress.sqlite";
        {
            tg::Progress p(db,route.key);
            std::cout<<"progress backend: "<<p.backend()<<'\n';
            ensure(p.state("p0001")==0,"initial progress state");
            p.set("p0001",1);
            ensure(p.state("p0001")==1,"done state");
            tg::Progress on_other(db,other.key);
            ensure(on_other.state("p0001")==0,"data leaked across route keys");
        }
        {
            tg::Progress p(db,route.key);
            ensure(p.state("p0001")==1,"persisted done state missing");
            p.set("p0001",2);
        }
        {
            tg::Progress p(db,route.key);
            ensure(p.state("p0001")==2,"persisted skipped state missing");
            p.set("p0001",0);
        }
        {
            tg::Progress p(db,route.key);
            ensure(p.state("p0001")==0,"persisted reopen state missing");
            tg::Navigation nav(route,p);
            ensure(nav.index()==0,"navigation did not select first pending point");
            ensure(nav.mark(1,5.0) && nav.completed()==1 && !nav.skipped() && nav.index()==-1 && p.state("p0001")==1,"manual mark and advance");
            ensure(nav.undo(8.99) && !nav.completed() && !nav.skipped() && nav.index()==0 && p.state("p0001")==0,"undo within four seconds");
            ensure(nav.mark(2,10.0) && !nav.completed() && nav.skipped()==1 && nav.index()==-1,"skip and advance");
            ensure(!nav.undo(14.01) && p.state("p0001")==2,"expired undo did not remain skipped");
        }
        {
            tg::Progress p(w.dir/"fallback",route.key,false);
            ensure(std::string_view(p.backend())=="atomic-json","could not force JSON fallback");
            p.set("p0001",1);
        }
        {
            tg::Progress p(w.dir/"fallback",route.key,false);
            ensure(p.state("p0001")==1,"JSON fallback did not persist");
        }
        std::cout<<"storage tests passed\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
