#pragma once
#include "image.hpp"
#include <array>
#include <bit>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>

namespace gt {
static_assert(std::endian::native == std::endian::little, "GMAP v1 requires little endian");
constexpr unsigned tile_size = 128, levels = 4, tile_area = tile_size * tile_size;
constexpr unsigned tile_bytes = tile_area * 2 + 4;
constexpr char signature[] = "GMAP1\r\n";
struct Header {
    char magic[8]{};
    std::uint32_t version{1}, width{}, height{}, layers{}, nlevels{levels}, tile{tile_size};
    double pixels_per_meter{};
    std::uint64_t bytes{};
    std::uint32_t index_checksum{}, flags{3};
    std::uint64_t reserved{};
};
struct Level {
    std::uint32_t width, height, columns, rows;
    std::uint64_t offset, length;
};
static_assert(sizeof(Header)==64 && sizeof(Level)==32);
static_assert(std::is_trivially_copyable_v<Header> && std::is_trivially_copyable_v<Level>);
inline std::uint32_t checksum(const void *p, std::size_t n, std::uint32_t h = 2166136261U) {
    auto a = static_cast<const byte *>(p);
    for (std::size_t i=0;i<n;++i) h = (h ^ a[i]) * 16777619U;
    return h;
}
inline std::uint32_t metadata_hash(Header h, const std::vector<Level>& v) {
    h.index_checksum = 0;
    return checksum(v.data(), v.size()*sizeof(Level), checksum(&h,sizeof(h)));
}
inline void check_geometry(const Header &h) {
    if (h.width < 32 || h.height < 32 || h.width > 65535 || h.height > 65535 ||
        std::uint64_t(h.width)*h.height > 268435456 || !h.layers || h.layers>64 ||
        !std::isfinite(h.pixels_per_meter) || h.pixels_per_meter < .001 ||
        h.pixels_per_meter > 1e5)
        throw std::invalid_argument("invalid map size, layer count or calibration");
}
inline std::vector<Level> layout(Header &h) {
    check_geometry(h);
    std::vector<Level> out(h.layers * levels);
    std::uint64_t offset = sizeof(Header) + out.size()*sizeof(Level);
    for (unsigned z=0; z<h.layers; ++z) {
        auto w=h.width, b=h.height;
        for (unsigned i=0;i<levels;++i) {
            auto nx=(w+tile_size-1)/tile_size, ny=(b+tile_size-1)/tile_size;
            std::uint64_t bytes=std::uint64_t(nx)*ny*tile_bytes;
            out[z*levels+i] = Level{w,b,nx,ny,offset,bytes};
            offset+=bytes;
            w=(w+1)/2; b=(b+1)/2;
        }
    }
    h.bytes=offset;
    return out;
}
void build_map(const std::filesystem::path &out, unsigned layers, double ppm,
               const std::function<Plane(unsigned)> &read_layer);

struct TileHealth {
    std::uint64_t hits{},misses{},checked{},invalid{};
};
class Map {
    struct Mapping;
    std::unique_ptr<Mapping> file_;
    Header header_{};
    std::vector<Level> index_;
    struct Block {
        std::uint64_t offset{}, age{};
        std::array<byte, 2*tile_area> pixels;
    };
    std::array<Block,9> lru_;
    // Mapping is immutable for this handle. One byte/tile, allocated once.
    std::vector<byte> checked_;
    TileHealth health_{};
    std::uint64_t time_{};
    const byte *lookup(const Level &d, unsigned i, unsigned j);
public:
    explicit Map(const std::filesystem::path &path);
    ~Map();
    TileHealth health() const {return health_;}
    const Header &info() const { return header_; }
    const Level &level(unsigned layer, unsigned mip) const {
        if (layer>=header_.layers || mip>=levels) throw std::out_of_range("invalid map layer");
        return index_[layer*levels+mip];
    }
    // Rectangles outside the map are clamped, never wrapped across tiles.
    void region(unsigned layer, unsigned mip, int x, int y, int w, int h,
                Plane &gray, Plane *edge = nullptr);
};
} // namespace gt
