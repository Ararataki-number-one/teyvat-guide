#include "app/route_index.hpp"
#include "overlay/theme.hpp"
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
using namespace tg;
namespace {
void check(bool ok,const char *reason) {if(!ok) throw std::runtime_error(reason);}
void pixel(Byte *p,bool gold=false) {
    p[0]=gold?20:255;p[1]=gold?200:255;p[2]=255;p[3]=255;
}
void prompt(CaptureFrame &f,bool warm=true) {
    for(int y=9;y<29;++y) for(int x=9;x<29;++x) {
        pixel(f.prompt.at(x,y));pixel(f.prompt.at(x+25,y),warm);
    }
    for(int u:{6,10}) for(int v:{6,10,14}) if(u!=10 || v!=14)
        std::fill_n(f.prompt.at(9+u,9+v),3,0);
}
void line(CaptureFrame &f,int row) {
    for(int y=row;y<row+30;++y) {
        for(int x=10;x<45;++x) pixel(f.loot.at(x,y),true);
        for(int x=91;x<120;++x) pixel(f.loot.at(x,y));
    }
}
void stars(CaptureFrame &f,int cx,int cy) {
    for(int i=-4;i<=4;++i){pixel(f.map.at(cx+i,cy));pixel(f.map.at(cx,cy+i));}
}
void detector_cases() {
    auto frame=std::make_unique<CaptureFrame>();auto &f=*frame;
    Target chest{8,Kind::chest,6.};
    CaptureIntent intent{8,true,1};
    check(intent.wants_aux(chest),"automatic, near");
    check(!CaptureIntent{8,false,1}.wants_aux(chest),"manual mode");
    check(intent.wants_aux({8,Kind::chest,25}) && !intent.wants_aux({8,Kind::chest,25.01}),
          "distance boundary");
    check(!intent.wants_aux({8,Kind::unknown,1}) && !intent.wants_aux({7,Kind::chest,1}),
          "unknown and stale index");
    check(!intent.matches(f,chest),"initial map-only frame");
    f.aux_fresh=true;f.aux_target=8;f.gate=1;
    check(intent.matches(f,chest) && !CaptureIntent{8,true,2}.matches(f,chest),"capture generation");
    for(int scenario=0;scenario<6;++scenario) {
        Detector d;
        f.aux_fresh=true;f.aux_target=8;f.time=0;f.gate=1;
        f.prompt.bgra.fill(0);f.loot.bgra.fill(0);
        prompt(f);line(f,24);
        check(d.observe(chest,f)<0,"cannot mark first frame");
        f.time+=.125;check(d.observe(chest,f)<0,"preexisting loot");
        f.prompt.bgra.fill(0);f.loot.bgra.fill(0);
        line(f,75); // retained row moves by 51 pixels
        if(scenario) line(f,140); // duplicate new line, no zero-loot transition
        if(scenario==2) f.invalidate_aux();
        if(scenario==3) ++f.gate;
        if(scenario==4) ++f.epoch;
        if(scenario==5) f.aux_target=9;
        f.time+=.125;
        check(d.observe(chest,f)==(scenario==1?8:-1),"shift vs new row, stale buffer or generation");
        check(d.inferences()==1 && d.loot_inferences()==unsigned(scenario==1),"event-only INT8 calls");
    }
    f.aux_target=8;f.aux_fresh=true;
    for(int x:{62,70,72,165}) {
        Detector d;
        Target eye{8,Kind::oculus,12.,62,80};
        f.loot.bgra.fill(0);stars(f,x,80);f.time=0;
        check(d.observe(eye,f)<0,"first star");
        f.time=.125;check(d.observe(eye,f)<0,"steady star");
        f.map.bgra.fill(0);line(f,20);f.time=.25;
        check(d.observe(eye,f)==(x<=71?8:-1),"projected 9-pixel star test");
    }
    Detector d;Target q{8,Kind::investigate,12.};
    f.time=0;f.loot.bgra.fill(0);prompt(f,false);
    d.observe(q,f);f.time=.125;d.observe(q,f);
    f.prompt.bgra.fill(0);line(f,20);f.time=.25;
    check(d.observe(q,f)==8,"white investigate evidence");
}
void model_cases() {
    auto file=std::filesystem::temp_directory_path()/("tg-model-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count())+".tgint8");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {std::error_code ec;std::filesystem::remove(path,ec);}
    } cleanup{file};
    auto m=Model::builtin();
    std::ostringstream s;
    s<<"TGINT8 1 16 2\n";
    auto write=[&](const char *label,Head h) {
        s<<label<<' '<<h.bias<<' '<<h.threshold;
        for(auto w:h.weights) s<<' '<<int(w);
        s<<'\n';
    };
    write("interaction",m.interaction);write("loot",m.loot);
    std::ofstream(file)<<s.str();
    auto got=Model::read(file);
    check(got.loot.weights==m.loot.weights && got.interaction.weights==m.interaction.weights &&
          got.loot.bias==m.loot.bias && got.interaction.threshold==m.interaction.threshold,"roundtrip");
    for(auto text:{s.str()+"junk","TGINT8 1 16 2\ninteraction 0 0 128 "+s.str(),
                   std::string("TGINT8 2 16 2"),std::string(4100,'1'),std::string()}) {
        std::ofstream(file)<<text;bool failed=false;
        try {(void)Model::read(file);} catch(const std::invalid_argument &) {failed=true;}
        check(failed,"invalid model was accepted");
    }
    std::array<Byte,24> raw{};
    for(int i=0;i<6;++i) pixel(raw.data()+i*4);
    auto f=features({raw.data(),3,2,12});
    check(f[0]==127 && !f[1] && !f[2] && !f[3] && !f[4] && !f[5] &&
          f[6]==127 && f[7]==127 && f[13]==0 && f[14]==127 && f[15]==127,"band scaling");
}
void guidance() {
    PassBy p;
    auto visit=[&](double dist,double now,int id=1){return p.update({id,Kind::chest,dist},now);};
    check(!visit(8,0) && !visit(21,.1),"strict entry");
    check(!visit(7,.2) && !visit(20,.3) && visit(20.01,.4) && !visit(22,.5),"one-shot pass-by");
    check(!visit(5,.6) && !visit(24,.7,2),"new target resets pass-by");
    check(!visit(5,.8) && !visit(24,3.),"stale fixes reset pass-by");
    auto itto=tray_pixels(Theme::itto),minimal=tray_pixels(Theme::minimal);
    check(itto!=minimal && !itto[0] && itto[32*16+16] &&
          std::count(itto.begin(),itto.end(),0xffe8453cu)>10 &&
          std::count(itto.begin(),itto.end(),0xffffd166u)>10,"custom 32x32 theme icons");
    for(auto image:{itto,minimal}) for(auto rgba:image)
        for(int k=0;k<3;++k) check(((rgba>>(8*k))&255u)<=(rgba>>24),"premultiplied icon");
    check(std::wstring(cue_text(Theme::itto,{Cue::marked,12}).data())==
          L"哈哈！本大爷收下 #12 了！[Alt+Z 撤销]","Itto feedback");
    check(std::wstring(cue_text(Theme::minimal,{Cue::marked,12}).data())==
          L"已标记 #12   [Alt+Z 撤销]","neutral feedback");
    check(std::wstring(cue_text(Theme::minimal,{Cue::pass}).data())==
          L"路过未标？按 F9 标记","pass-by feedback");
    for(auto line:{idle_text(Theme::minimal),transition_text(Theme::minimal),complete_text(Theme::minimal)})
        check(std::wstring_view(line).find_first_of(L"丑爷荒")==std::wstring_view::npos,"minimal language");
}
void route_cases() {
    std::vector<Waypoint> path{{0,100,0,0,0},{200,100,1,0,0},{0,100,2,1,0},
                               {200,100,3,1,0},{0,100,4,0,1},{200,100,5,0,1}};
    std::vector<Point> points(4);
    for(int i=0;i<4;++i) static_cast<Waypoint&>(points[i])={100,100,1.,i==2,i==3};
    RouteIndex index(path,points);
    gt_pose pose{100,100,0,.9,1,0,0,GT_LOCAL};
    auto s=index.slice(0,pose,8);
    check(s.edge_count==1 && s.edges[0]==1 && s.point_count==1 && s.symbols[0]==1 &&
          s.progress==.5,"crossing edge, no unrelated layer or segment");
    check(!index.slice(2,pose,8).edge_count,"off-layer");
    check(index.slice(3,pose,8).edges[0]==5,"segment grouping");
    check(!index.slice(-1,pose,8).edge_count,"completed route");
}
}
int main() try {
    detector_cases();model_cases();guidance();route_cases();
    std::cout<<"R1 runtime passed: distance gate, generation, scroll history, target star, INT8, "
                "pass-by, themes, premultiplied icon, route geometry.\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
