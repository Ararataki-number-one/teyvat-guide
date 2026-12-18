#include "../map/gmap.hpp"
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#define STBI_MAX_DIMENSIONS 65535
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_PNM
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

namespace fs = std::filesystem;
namespace {
gt::Plane read_layer(const fs::path &path) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    auto len=f.tellg();
    if(!f || len<2 || len>512*1024*1024) throw std::runtime_error("missing, empty or oversized source image");
    std::vector<gt::byte> bytes(static_cast<std::size_t>(len));
    f.seekg(0);
    if(!f.read(reinterpret_cast<char *>(bytes.data()),len)) throw std::runtime_error("short image read");
    int w=0, h=0, c=0;
    if(!stbi_info_from_memory(bytes.data(),int(len),&w,&h,&c) || w<32 || h<32 ||
       w>65535 || h>65535 || std::uint64_t(w)*h>268435456)
        throw std::runtime_error("expected 32..65535 px PNG, JPEG/JPG, BMP, P5 or P6, <=256 Mi pixels");
    std::unique_ptr<gt::byte,decltype(&stbi_image_free)> rgb(
        stbi_load_from_memory(bytes.data(),int(len),&w,&h,&c,3),stbi_image_free);
    if(!rgb) throw std::runtime_error("image decoding failed");
    gt::Plane plane;
    plane.init(w,h);
    for(std::size_t i=0; i<plane.data.size(); ++i) {
        auto p=rgb.get()+3*i;
        plane.data[i]=gt::luminance(p[0],p[1],p[2]);
    }
    return plane;
}

int run(const std::vector<fs::path> &args) {
    fs::path out;
    double ppm=1;
    std::vector<fs::path> layers;
    for(std::size_t i=1;i<args.size();++i) {
        if(args[i]=="--help" || args[i]=="-h") {
            std::cout << "gmap-build --output map.gmap [--pixels-per-meter 1.0] surface.png [cave.bmp ...]\n"
                         "Inputs: PNG, JPEG/JPG, BMP, binary PPM / PGM; same size and origin. Layer 0 is first.\n";
            return 0;
        } else if((args[i]=="--output" || args[i]=="-o") && i+1<args.size()) out=args[++i];
        else if(args[i]=="--pixels-per-meter" && i+1<args.size()) {
            auto s=args[++i].string();
            std::size_t used=0;
            ppm=std::stod(s,&used);
            if(used!=s.size()) throw std::invalid_argument("bad pixels-per-meter argument");
        } else if(args[i].native().rfind(fs::path("-").native(),0)==0)
            throw std::invalid_argument("unknown or incomplete option; see --help");
        else layers.push_back(args[i]);
    }
    if(out.empty() || layers.empty() || layers.size()>64)
        throw std::invalid_argument("expected --output map.gmap and 1..64 layer images; see --help");
    for(const auto &p:layers) {
        std::error_code ec;
        if(fs::equivalent(out,p,ec)) throw std::invalid_argument("output cannot overwrite an input");
    }
    gt::build_map(out,unsigned(layers.size()),ppm,[&](unsigned i){ return read_layer(layers.at(i)); });
    gt::Map check(out);
    auto &m=check.info();
    std::cout << "GMAP v1 " << m.width << 'x' << m.height << " layers=" << m.layers
              << " levels=" << m.nlevels << " ppm=" << m.pixels_per_meter
              << " bytes=" << m.bytes << '\n';
    return 0;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t **argv)
#else
int main(int argc,char **argv)
#endif
{
    try { return run({argv,argv+argc}); }
    catch(const std::exception &e) { std::cerr<<"gmap-build: "<<e.what()<<'\n'; return 1; }
}
