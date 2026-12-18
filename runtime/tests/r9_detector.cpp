#include "detector/detector.hpp"
#include <fstream>
#include <filesystem>
#include <iostream>
#include <memory>
#include <vector>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb/stb_image.h>
using namespace tg;
namespace fs=std::filesystem;
void ensure(bool b,const char *why) {if(!b) throw std::runtime_error(why);}
template<int W,int H>
void read_fixture(Buffer<W,H> &out,const fs::path &p,double exposure) {
    std::ifstream stream(p,std::ios::binary);
    ensure(bool(stream),"open local R5 fixture");
    std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(stream),{}};
    int w=0,h=0,n=0;
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> raw(
        stbi_load_from_memory(bytes.data(),int(bytes.size()),&w,&h,&n,4),stbi_image_free);
    ensure(raw && w==W && h==H,"decode local fixture");
    for(int i=0;i<w*h;++i) {
        for(int c=0;c<3;++c) out.bgra[4*i+c]=Byte(std::clamp(std::lround(raw.get()[4*i+2-c]*exposure),0L,255L));
        out.bgra[4*i+3]=255;
    }
}
void run(const fs::path &dir,double exp) {
    auto real=std::make_unique<Buffer<300,120>>();read_fixture(*real,dir/"real_prompt_chest_300x120.png",exp);
    auto loot=std::make_unique<Buffer<300,200>>();read_fixture(*loot,dir/"real_loot_chest_300x200.png",exp);
    auto e=chest_loot_evidence(*loot);bool locked=white_chest_prompt(*real);
    std::cout<<"exposure="<<exp<<" chest="<<locked<<" rose="<<e.rose_pixels<<" violet="<<e.violet_pixels<<" bands="<<e.text_bands<<std::endl;
    ensure(locked,"real white chest rejected");ensure(e.pink() && e.violet_pixels>25 && e.crowded(),"real multicolored crowded loot cues rejected");
    auto frame=std::make_unique<CaptureFrame>();Target target{3,Kind::chest,12.};
    for(int test=0;test<8;++test) {
        Detector d;
        frame->loot.bgra.fill(0);frame->gate=0;frame->aux_fresh=true;frame->aux_target=3;frame->time=1;
        frame->prompt=*real;
        if(test==1 || test==2) {
            // Preserve the real key but substitute a speech-like solid block or NPC.
            for(int y=39;y<=59;++y) for(int x=81;x<=105;++x) {
                int dx=x-93,dy=y-46;
                bool bust=dx*dx+dy*dy<=20 || (y>=52 && 3*dx*dx+8*(y-59)*(y-59)<380);
                std::fill_n(frame->prompt.at(x,y),3,Byte(std::min(255L,std::lround(exp*(test==1||bust?239:55)))));
            }
            ensure(!white_chest_prompt(frame->prompt),"NPC/solid false positive");
        }
        auto reward=[&]{
            for(int y=70;y<92;++y) for(int x=0;x<22;++x) {
                auto p=frame->loot.at(24+x,y);
                for(int c=0;c<3;++c) p[c]=Byte(std::min(255.,exp*std::array<int,3>{150,88,236}[c]));
                if(x%5<3) std::fill_n(frame->loot.at(98+x,y),3,Byte(std::min(255.,exp*239)));
            }
        };
        if(test==4) reward(); // baseline, not a new line
        ensure(d.observe(target,*frame)<0,"early mark");
        frame->time+=.125;
        if(test!=3) ensure(d.observe(target,*frame)<0,"prompt alone marked");
        frame->time+=.125;frame->prompt.bgra.fill(0);
        ensure(d.observe(target,*frame)<0,"disappearance alone marked");
        frame->time+=.125;
        if(test==5) frame->loot=*loot; // static genuine burst, never enough to attribute
        else if(test!=6) reward();
        if(test==7) ++frame->gate; // different capture intent
        ensure(d.observe(target,*frame)==(test==0?3:-1),"positive/negative controlled sequence");
        frame->time+=.125;ensure(d.observe(target,*frame)<0,"duplicate mark");
    }
}
int main(int argc,char **argv) try {
    ensure(argc==2,"expected local fixture directory");
    // Saturation/quantization can make an interior gain harder than either endpoint.
    for(int percent=82;percent<=118;++percent) run(argv[1],percent/100.);
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
