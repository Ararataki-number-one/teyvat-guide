#include "series.hpp"
#include <iostream>
#include <memory>

#ifdef _WIN32
int wmain(int argc,wchar_t **argv)
#else
int main(int argc,char **argv)
#endif
try {
    if(argc<2 || argc>3) {
        std::cerr<<"usage: tg-series-check series.json|part.groute [map.gmap]\n";return 2;
    }
    auto series=tg::load_series(argv[1]);
    if(argc==3) {
        auto file=std::filesystem::path(argv[2]);
        auto utf=file.u8string();
        std::unique_ptr<gt_tracker,decltype(&gt_close)> map(
            gt_open(reinterpret_cast<const char *>(utf.c_str())),gt_close);
        gt_map_info info{};
        if(!map || gt_info(map.get(),&info)) throw std::runtime_error(gt_last_error());
        series.verify(file,info);
    }
    std::size_t ready=0,missing=0,points=0,waypoints=0,thumbs=0;
    for(auto &part:series.parts) {
        std::cout<<'P'<<part.number<<" role="<<part.role;
        if(part.metadata_only()) {
            ++missing;
            std::cout<<" metadata-only\n";continue;
        }
        if(!part.route || !part.reason.empty()) throw std::runtime_error("P"+std::to_string(part.number)+": "+part.reason);
        auto &route=*part.route;
        for(auto &p:route.points) if(!p.thumbnail.empty()) {
            (void)route.read_thumb(p.thumbnail);++thumbs;
        }
        ++ready;
        points+=route.points.size();waypoints+=route.waypoints.size();
        std::cout<<" points="<<route.points.size()<<" waypoints="<<route.waypoints.size()<<'\n';
    }
    std::cout<<"SERIES OK bvid="<<series.bvid<<" parts="<<series.parts.size()<<" compiled="<<ready
             <<" metadata_only="<<missing<<" points="<<points<<" waypoints="<<waypoints
             <<" thumbnails="<<thumbs<<" map_validated="<<(argc==3 && ready?"yes":"no")<<'\n';
    return 0;
} catch(const std::exception &e) {
    std::cerr<<"tg-series-check: "<<e.what()<<'\n';return 1;
}

