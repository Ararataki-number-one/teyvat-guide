#pragma once
#include "../../core/api/gtrack_c_api.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
namespace tg {
inline bool valid_bvid(std::string_view s) {
    return s.size()==12 && s.starts_with("BV") && std::all_of(s.begin()+2,s.end(),[](unsigned char c){
        return (c>='A'&&c<='Z') || (c>='a'&&c<='z') || (c>='0'&&c<='9');
    });
}
enum class Realm : std::uint8_t { normal, shadow_realm };
struct Waypoint {
    double x{}, y{}, t{};
    std::int32_t layer{}, segment{};
    Realm realm{};
    int realm_index{}; // 0 = unspecified. Never a substitute for the physical map layer.
    bool same_space(const Waypoint &p) const {
        return layer==p.layer && realm==p.realm && realm_index==p.realm_index;
    }
};
struct Point : Waypoint {
    std::string id,kind,hint,thumbnail;
    int seq{}; // explicitly reviewed collection_id only
    std::string label; // display-only candidate; never an identity
};
// Segment-entry navigation aid, never a collectible or a progress identity.
// The entry time/realm is inherited from the first sample of the segment.
struct Teleport : Waypoint {
    std::string kind,label,thumbnail;
};
class Route {
public:
    std::string map,key,title,map_sha256,bvid;
    int part{};
    std::vector<Waypoint> waypoints;
    std::vector<Point> points;
    std::vector<Teleport> teleports;
    const Teleport* teleport_for(std::int32_t segment) const;
    std::vector<std::uint8_t> read_thumb(const std::string& name) const;
private:
    explicit Route(const std::filesystem::path& file);
    struct Entry { std::uint64_t local{}, payload{}; std::uint32_t size{}, crc{}; };
    std::filesystem::path file_;
    std::unordered_map<std::string,Entry> members_;
    std::vector<std::uint8_t> read(std::string_view name) const;
    std::vector<std::uint8_t> checked_thumb(const std::string& name,bool teleport) const;
    friend Route load_route(const std::filesystem::path&);
};
Route load_route(const std::filesystem::path& file);
void validate_geometry(const Route& route,const std::filesystem::path& path,const gt_map_info& info);
void validate_map(const Route& route,const std::filesystem::path& path,const gt_map_info& info);
}
