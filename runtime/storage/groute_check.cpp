#include "route.hpp"
#include <iostream>
#include <memory>
#include <string>

namespace {
int run(int argc,const std::filesystem::path& route_path,const std::filesystem::path& map_path) {
    if(argc<2 || argc>3) {
        std::cerr<<"usage: groute-check route.groute [map.gmap]\n";
        return 2;
    }
    auto route=tg::load_route(route_path);
    std::size_t thumbnails=0;
    for(const auto& p:route.points) if(!p.thumbnail.empty()){
        (void)route.read_thumb(p.thumbnail);++thumbnails;
    }
    // Teleport members already passed CRC and static WebP shape checks at load.
    thumbnails+=route.teleports.size();
    if(argc==3) {
        const auto u=map_path.u8string();
        const std::string name(reinterpret_cast<const char*>(u.data()),u.size());
        std::unique_ptr<gt_tracker,decltype(&gt_close)> t(gt_open(name.c_str()),gt_close);
        if(!t) throw std::runtime_error(gt_last_error());
        gt_map_info info{};
        if(gt_info(t.get(),&info)!=0) throw std::runtime_error(gt_last_error());
        tg::validate_map(route,map_path,info);
    }
    std::cout<<"GROUTE OK map="<<route.map<<" waypoints="<<route.waypoints.size()
             <<" points="<<route.points.size()<<" thumbnails="<<thumbnails
             <<" teleports="<<route.teleports.size()<<" map_validated="<<(argc==3?"yes":"no")<<"\n";
    return 0;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv)
#else
int main(int argc,char** argv)
#endif
{
    try { return run(argc,argc>=2?std::filesystem::path(argv[1]):std::filesystem::path{},
                     argc>=3?std::filesystem::path(argv[2]):std::filesystem::path{}); }
    catch(const std::exception& e) { std::cerr<<"groute-check: "<<e.what()<<"\n";return 1; }
}
