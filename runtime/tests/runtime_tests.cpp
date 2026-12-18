#include "app/navigation.hpp"
#include <atomic>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
using namespace tg;
namespace {
void check(bool ok,const char *message) {if(!ok) throw std::runtime_error(message);}
void queue_test() {
    Ring<int,3> ring;
    for(int i=0;i<3;++i) {*ring.begin_write()=i;ring.commit();}
    check(*ring.begin_read(1)==1 && *ring.begin_read(2)==2 && !ring.begin_read(3) &&
          ring.ready_count()==3,"lookahead must not consume/reserve slots");
    check(!ring.begin_write(),"queue overwrote unread slot");
    for(int i=0;i<3;++i) {check(*ring.begin_read()==i,"bad initial FIFO");ring.release();}
    check(!ring.begin_read(),"queue not empty");
    std::atomic<bool> bad{};
    std::jthread consumer([&] {
        for(int i=0;i<100000;++i) {
            const int *p{};
            while(!(p=ring.begin_read())) std::this_thread::yield();
            if(*p!=i) bad=true;
            ring.release();
        }
    });
    for(int i=0;i<100000;++i) {
        int *p{};
        while(!(p=ring.begin_write())) std::this_thread::yield();
        *p=i;ring.commit();
    }
    consumer.join();
    check(!bad && !ring.begin_read(),"concurrent SPSC");
}
void geometry() {
    auto layout=hud_layout(1920,1080);
    check(layout.map==Rect{63,20,210,210} && layout.prompt==Rect{1120,498,300,120} &&
          layout.loot==Rect{55,440,300,200},"1080p reference layout");
    auto wide=hud_layout(5120,1440);
    check(wide.map.w==280 && wide.prompt.x>2560 && wide.loot.x<150,"ultrawide anchors");
    check(hud_layout(3840,2160).map==Rect{126,40,420,420},"4K layout");
    bool rejected=false;
    try {(void)hud_layout(1920,1080,{{1800,20,240,240},{},{}});}
    catch(const std::invalid_argument &){rejected=true;}
    check(rejected,"out-of-range ROI");
    check(half_float(0x3c00)==1.f && half_float(0xc000)==0.f &&
          half_float(0x7e00)==0.f && hdr_to_sdr(0x3c00)>180 &&
          hdr_to_sdr(0x3c00)<200 && hdr_to_sdr(0x4000)>hdr_to_sdr(0x3c00),"FP16 HDR transfer");
    XY a{-5,0},b{5,0};
    check(clip_circle(a,b,2) && std::abs(a.x+2)<1e-9 && std::abs(b.x-2)<1e-9,"segment clip");
    a={0,3};b={1,3};check(!clip_circle(a,b,2),"outside segment");
    gt_pose p{80,120,0,.97,2,90,0,GT_LOCAL};
    Waypoint q{100,120,0,0,0};
    auto xy=map_offset(p,q,240);
    check(std::abs(xy.x)<1e-8 && std::abs(xy.y+10)<1e-8,"inverse overlay transform");
    Fix f{p,10,4,8,1};
    check(std::abs(f.extrapolate(10.1).x-80.4)<1e-8 &&
          std::abs(f.extrapolate(11.049).x-80.8)<1e-8 &&
          f.extrapolate(11.051).status==GT_LOST,"display expiry and 200ms extrapolation cap");
}
void state_machine() {
    Detector d;
    Target chest{8,Kind::chest,4.};
    Signals open{true,false,false,Kind::chest}, loot{false,false,true,Kind::unknown};
    check(d.update(chest,0,open)<0 && d.update(chest,.125,loot)<0,"single-frame false trigger");
    check(d.update(chest,1,open)<0 && d.update(chest,1.12,open)<0 &&
          d.update(chest,1.25,{})<0 && d.update(chest,1.5,loot)==8,"chest transition");
    check(d.update(chest,1.7,loot)<0,"repeat trigger");
    Target other{9,Kind::investigate,10};
    d.update(other,6,open);d.update(other,6.12,open);
    check(d.update(other,6.25,loot)<0,"mismatched icon");
    d.update(chest,7,open);d.update(chest,7.12,open);
    check(d.update(other,7.25,loot)<0,"target changed");
    open.reward=true;
    d.update(chest,8,open);d.update(chest,8.12,open);
    check(d.update(chest,8.25,loot)<0,"pre-existing loot");
    open.reward=false;
    d.update(chest,9,open);d.update(chest,9.12,open);
    check(d.update(chest,12,loot)<0,"stale evidence");
    Target oculus{1,Kind::oculus,25.};
    Signals star{false,true,false,Kind::unknown};
    d.update(oculus,13,star);d.update(oculus,13.13,star);
    check(d.update(oculus,13.25,{})<0 && d.update(oculus,13.5,loot)==1,"star and pickup");
}
void pixels() {
    Detector d;
    Target chest{13,Kind::chest,12.};
    auto frame=std::make_unique<CaptureFrame>();
    frame->aux_fresh=true;frame->aux_target=chest.index;
    auto paint=[](Byte *p,bool warm=false){ p[0]=warm?20:255;p[1]=warm?200:255;p[2]=255;p[3]=255; };
    for(int y=9;y<29;++y) for(int x=9;x<29;++x) paint(frame->prompt.at(x,y));
    for(int i:{3,5,7}) for(int j:{3,5}) {
        if(i==7 && j==5) continue;
        auto b=frame->prompt.at(9+j*2,9+i*2);
        b[0]=b[1]=b[2]=0;
    }
    for(int y=9;y<29;++y) for(int x=34;x<54;++x) paint(frame->prompt.at(x,y),true);
    frame->time=1;
    check(d.observe({13,Kind::chest,25.01},*frame)<0 && !d.inferences(),"distance gate");
    check(d.observe(chest,*frame)<0 && d.inferences()==1,"INT8 trigger");
    frame->time=1.125;
    check(d.observe(chest,*frame)<0 && d.inferences()==1,"no repeated classification");
    frame->prompt.bgra.fill(0);frame->time=1.25;
    check(d.observe(chest,*frame)<0,"wait for reward");
    for(int y=10;y<40;++y) for(int x=10;x<45;++x) paint(frame->loot.at(x,y),true);
    for(int y=10;y<36;++y) for(int x=91;x<120;++x) paint(frame->loot.at(x,y));
    frame->time=1.375;
    check(d.observe(chest,*frame)==13,"BGRA chest + reward");
    Target item{22,Kind::oculus,4,62,80};
    frame->aux_target=item.index;
    frame->loot.bgra.fill(0);frame->time=7;
    for(int i=-4;i<=4;++i) {paint(frame->map.at(62+i,80)); paint(frame->map.at(62,80+i));}
    d.observe(item,*frame);frame->time+=.125;d.observe(item,*frame);
    frame->map.bgra.fill(0);frame->time+=.125;
    for(int y=12;y<42;++y) for(int x=10;x<45;++x) paint(frame->loot.at(x,y),true);
    for(int y=12;y<42;++y) for(int x=91;x<120;++x) paint(frame->loot.at(x,y));
    check(d.observe(item,*frame)==22,"BGRA star + reward");
}
}
int main() try {
    queue_test();geometry();state_machine();pixels();
    std::cout<<"Runtime tests passed: SPSC, geometry, FP16, synthetic detector and debounce.\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
