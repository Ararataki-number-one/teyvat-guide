// Independent synthetic tests for the Windows-free pickup decision component.
#include "../runtime/detector/detector.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace tg;
void need(bool v,const char* why){if(!v) throw std::runtime_error(why);}
void paint(unsigned char* v,unsigned b,unsigned g,unsigned r){
    v[0]=static_cast<unsigned char>(b);v[1]=static_cast<unsigned char>(g);
    v[2]=static_cast<unsigned char>(r);v[3]=255;
}
void logic() {
    Detector d;
    Target chest{7,Kind::chest,20.0};
    const Signals on{true,false,false,Kind::chest};
    const Signals reward{false,false,true,Kind::unknown};
    need(d.update(chest,10.00,on)==-1,"marked on first frame");
    need(d.update(chest,10.15,on)==-1,"marked while prompt still present");
    need(d.update(chest,10.30,{})==-1,"marked without new reward");
    need(d.update(chest,10.45,reward)==7,"missed confirmed chest");
    need(d.update(chest,10.60,reward)==-1,"duplicate mark");
    Detector unrelated;
    const Signals npc{true,false,false,Kind::unknown};
    unrelated.update(chest,12.00,npc);
    unrelated.update(chest,12.15,npc);
    need(unrelated.update(chest,12.30,reward)==-1,"wrong category marked");
    Detector premade;
    premade.update(chest,16.00,{true,false,true,Kind::chest});
    premade.update(chest,16.15,{true,false,true,Kind::chest});
    need(premade.update(chest,16.3,reward)==-1,"preexisting persistent loot marked");
    Detector far;
    Target outside{7,Kind::chest,25.01};
    far.update(outside,1.00,on);
    far.update(outside,1.15,on);
    need(far.update(outside,1.30,reward)==-1,"distance gate did not hold");
    Detector oculus;
    Target eye{9,Kind::oculus,25.0};
    const Signals star{false,true,false,Kind::unknown};
    oculus.update(eye,4.0,star);
    oculus.update(eye,4.125,star);
    need(oculus.update(eye,4.25,reward)==9,"lost oculus star and new reward did not confirm");
}
void visual() {
    Detector d;
    Target chest{5,Kind::chest,12.0};
    CaptureFrame f{};
    f.aux_fresh=true;f.aux_target=chest.index;
    constexpr int x0=15,y0=15,s=16;
    for(int y=y0;y<y0+s;++y) for(int x=x0;x<x0+s;++x)
        paint(f.prompt.at(x,y),240,240,240);
    for(const auto& [u,v]:std::initializer_list<std::pair<int,int>>{{3,3},{3,5},{3,7},{5,3},{5,5}})
        paint(f.prompt.at(x0+u*s/10,y0+v*s/10),30,30,30);
    for(int y=y0;y<y0+s;++y) for(int x=x0+s+5;x<x0+2*s+5;++x)
        paint(f.prompt.at(x,y),30,177,220);
    f.time=100;
    need(d.observe(chest,f)==-1,"visual prompt confirmed without loot");
    need(d.inferences()==1,"F/icon trigger did not start classifier");
    f.time=100.125;
    need(d.observe(chest,f)==-1 && d.inferences()==1,"classifier reran or committed on unchanged prompt");
    f.prompt={};
    for(int y=12;y<28;++y) for(int x=12;x<38;++x)
        paint(f.loot.at(x,y),30,170,220);
    for(int y=12;y<28;++y) for(int x=96;x<128;++x)
        paint(f.loot.at(x,y),240,240,240);
    f.time=100.25;
    need(d.observe(chest,f)==5,"visual prompt falling edge followed by loot not fused");
}
}
int main() {
    try { logic();visual();std::cout<<"detector smoke: logical cases and BGR frame fusion passed\n";return 0; }
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
