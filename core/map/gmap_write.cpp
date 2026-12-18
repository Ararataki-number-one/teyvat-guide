#include "gmap.hpp"
#include <chrono>
#include <cstring>
#include <fstream>

namespace gt {
void build_map(const std::filesystem::path &out, unsigned layers, double ppm,
               const std::function<Plane(unsigned)> &read_layer) {
    if (!layers || layers>64) throw std::invalid_argument("expected 1..64 layers");
    Plane gray = read_layer(0);
    Header h{};
    std::memcpy(h.magic, signature, 8);
    h.layers=layers;
    h.width=gray.w; h.height=gray.h;
    h.pixels_per_meter=ppm;
    auto index=layout(h);
    h.index_checksum=metadata_hash(h,index);

    auto tmp=out;
    tmp += ".part."+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    try {
        std::ofstream f;
        f.exceptions(std::ios::badbit | std::ios::failbit);
        f.open(tmp,std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char *>(&h),sizeof(h));
        f.write(reinterpret_cast<const char *>(index.data()),std::streamsize(index.size()*sizeof(Level)));
        Plane edge,small,scratch;
        std::array<byte,2*tile_area> tile;
        for (unsigned z=0; z<layers; ++z) {
            if (z) gray=read_layer(z);
            if (gray.w!=int(h.width) || gray.h!=int(h.height))
                throw std::invalid_argument("all layers need identical dimensions");
            for (unsigned i=0;i<levels;++i) {
                const auto &d=index[z*levels+i];
                scharr(gray,edge);
                for (unsigned y=0;y<d.rows;++y) for(unsigned x=0;x<d.columns;++x) {
                    for(unsigned v=0; v<tile_size; ++v) {
                        auto src_y=std::min(y*tile_size+v,d.height-1);
                        auto n=std::min(tile_size,d.width-x*tile_size);
                        for(unsigned c=0;c<2;++c) {
                            auto dst=tile.data()+c*tile_area+v*tile_size;
                            auto src=(c?edge:gray).row(src_y)+x*tile_size;
                            std::memcpy(dst,src,n);
                            std::fill(dst+n,dst+tile_size,src[n-1]);
                        }
                    }
                    auto hash=checksum(tile.data(),tile.size());
                    f.write(reinterpret_cast<const char *>(&hash),sizeof(hash));
                    f.write(reinterpret_cast<const char *>(tile.data()),tile.size());
                }
                if (i+1<levels) { half(gray,small,scratch); std::swap(gray,small); }
            }
        }
        if (std::uint64_t(f.tellp())!=h.bytes) throw std::runtime_error("incomplete map write");
        f.close();
        std::filesystem::rename(tmp,out);
    } catch (...) {
        std::error_code ec;
        std::filesystem::remove(tmp,ec);
        throw;
    }
}
} // namespace gt
