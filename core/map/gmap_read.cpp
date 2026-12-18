#include "gmap.hpp"
#include <cstring>
#include <limits>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gt {
struct Map::Mapping {
    const byte *base{};
    std::size_t length{};
#ifdef _WIN32
    HANDLE file=INVALID_HANDLE_VALUE, mapping=nullptr;
    void open(const std::filesystem::path &path) {
        file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                         FILE_FLAG_RANDOM_ACCESS,nullptr);
        LARGE_INTEGER n{};
        if(file==INVALID_HANDLE_VALUE || !GetFileSizeEx(file,&n) || n.QuadPart < 64 ||
           std::uint64_t(n.QuadPart) > std::numeric_limits<std::size_t>::max())
            throw std::runtime_error("cannot open map file");
        length=std::size_t(n.QuadPart);
        mapping=CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr);
        if(!mapping || !(base=static_cast<const byte *>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,0))))
            throw std::runtime_error("cannot map file");
    }
    ~Mapping() {
        if(base) UnmapViewOfFile(base);
        if(mapping) CloseHandle(mapping);
        if(file!=INVALID_HANDLE_VALUE) CloseHandle(file);
    }
#else
    void open(const std::filesystem::path &path) {
        int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);
        struct stat st{};
        if(fd<0) throw std::runtime_error("cannot open map file");
        if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size < 64 ||
           std::uint64_t(st.st_size) > std::numeric_limits<std::size_t>::max()) {
            ::close(fd); throw std::runtime_error("not a regular map file");
        }
        length=std::size_t(st.st_size);
        auto p=mmap(nullptr,length,PROT_READ,MAP_PRIVATE,fd,0);
        ::close(fd);
        if(p==MAP_FAILED) throw std::runtime_error("cannot map file");
        base=static_cast<const byte *>(p);
    }
    ~Mapping() { if(base) munmap(const_cast<byte *>(base),length); }
#endif
};

Map::Map(const std::filesystem::path &path): file_(std::make_unique<Mapping>()) {
    file_->open(path);
    std::memcpy(&header_,file_->base,sizeof(Header));
    auto &h=header_;
    if(std::memcmp(h.magic,signature,8) || h.version!=1 || h.nlevels!=levels ||
       h.tile!=tile_size || h.flags!=3 || h.reserved!=0 || h.bytes!=file_->length)
        throw std::runtime_error("bad GMAP header or length");
    Header expected=h;
    index_=layout(expected);
    // Comparing with a regenerated index rules out overlapping and forged offsets.
    if(h.bytes!=expected.bytes || h.index_checksum!=metadata_hash(h,index_) ||
       std::memcmp(file_->base+sizeof(Header),index_.data(),index_.size()*sizeof(Level)))
        throw std::runtime_error("corrupt GMAP index");
    checked_.resize(std::size_t((h.bytes-index_.front().offset)/tile_bytes));
}
Map::~Map()=default;

const byte *Map::lookup(const Level &d, unsigned i, unsigned j) {
    std::uint64_t offset=d.offset+(std::uint64_t(j)*d.columns+i)*tile_bytes;
    Block *oldest=&lru_[0];
    ++time_;
    for(auto &b:lru_) {
        if(b.offset==offset) { ++health_.hits; b.age=time_; return b.pixels.data(); }
        if(b.age<oldest->age) oldest=&b;
    }
    auto src=file_->base+offset;
    ++health_.misses;
    auto &status=checked_[std::size_t((offset-index_.front().offset)/tile_bytes)];
    if(!status) {
        std::uint32_t stored;
        std::memcpy(&stored,src,4);
        status=checksum(src+4,2*tile_area)==stored?1:2;
        ++health_.checked;
        if(status==2) ++health_.invalid;
    }
    if(status!=1) throw std::runtime_error("corrupt GMAP tile");
    std::memcpy(oldest->pixels.data(),src+4,2*tile_area);
    oldest->offset=offset; oldest->age=time_;
    return oldest->pixels.data();
}

void Map::region(unsigned layer, unsigned mip, int x, int y, int w, int h,
                 Plane &gray, Plane *edge) {
    const auto &d=level(layer,mip);
    gray.init(w,h);
    if(edge) edge->init(w,h);
    int max_x=int(d.width)-1, max_y=int(d.height)-1;
    for(int v=0; v<h;) {
        int sy=std::clamp(y+v,0,max_y);
        int rows = y+v < 0 ? -(y+v) : (sy==max_y ? h-v :
            std::min(int(tile_size)-sy%int(tile_size),max_y-sy+1));
        rows=std::min(rows,h-v);
        for(int u=0; u<w;) {
            int sx=std::clamp(x+u,0,max_x);
            int cols = x+u<0 ? -(x+u) : (sx==max_x ? w-u :
                std::min(int(tile_size)-sx%int(tile_size),max_x-sx+1));
            cols=std::min(cols,w-u);
            const auto *tile=lookup(d,sx/tile_size,sy/tile_size);
            for(int r=0;r<rows;++r) {
                const auto *src=tile+(std::clamp(y+v+r,0,max_y)%tile_size)*tile_size+(sx%tile_size);
                auto copy=[&](byte *dst,const byte *p) {
                    if(x+u<0 || sx==max_x) std::memset(dst,p[0],cols);
                    else std::memcpy(dst,p,cols);
                };
                copy(gray.row(v+r)+u,src);
                if(edge) copy(edge->row(v+r)+u,src+tile_area);
            }
            u+=cols;
        }
        v+=rows;
    }
}
} // namespace gt
