#include "detector/detector.hpp"
#include <iostream>
#include <memory>
#include <string>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace tg;
namespace {
bool read_pixels(Byte *buf,std::size_t n) {
    if(std::cin.read(reinterpret_cast<char *>(buf),std::streamsize(n))) return true;
    if(std::cin.eof() && !std::cin.gcount()) return false;
    throw std::invalid_argument("truncated BGRA input");
}
}
int main(int argc,char **argv) try {
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
#endif
    if(argc!=5 && argc!=6)
        throw std::invalid_argument("usage: tg-detector-probe <path|-> <interaction|loot> W H / replay KIND X Y");
    Model model=std::string_view(argv[1])=="-"?Model::builtin():Model::read(argv[1]);
    std::string_view mode=argv[2];
    if(mode=="replay" && argc==6) {
        Target t{0,kind_of(argv[3]),4.,std::stod(argv[4]),std::stod(argv[5])};
        if(!t.valid()) throw std::invalid_argument("unknown replay kind");
        auto f=std::make_unique<CaptureFrame>();
        Detector detector(model);
        f->aux_fresh=true;f->aux_target=0;
        while(read_pixels(f->map.bgra.data(),f->map.bgra.size())) {
            if(!read_pixels(f->prompt.bgra.data(),f->prompt.bgra.size()) ||
               !read_pixels(f->loot.bgra.data(),f->loot.bgra.size()))
                throw std::invalid_argument("incomplete replay frame");
            int marked=detector.observe(t,*f);
            std::cout<<(marked>=0)<<' '<<detector.inferences()<<'\n';
            f->time+=.125;
        }
    } else if((mode=="interaction" || mode=="loot") && argc==5) {
        int w=std::stoi(argv[3]),h=std::stoi(argv[4]);
        if(w<1 || w>300 || h<1 || h>240) throw std::invalid_argument("unsupported crop size");
        auto &head=mode=="interaction"?model.interaction:model.loot;
        std::vector<Byte> raw(4*w*h);
        while(read_pixels(raw.data(),raw.size())) {
            auto f=features({raw.data(),w,h,4*w});
            std::cout<<head.score(f)<<' '<<head.threshold<<' '<<head.accepts(f);
            for(auto x:f) std::cout<<' '<<int(x);
            std::cout<<'\n';
        }
    } else throw std::invalid_argument("bad probe arguments");
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
