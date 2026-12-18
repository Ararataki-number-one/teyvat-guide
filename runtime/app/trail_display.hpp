#pragma once
#include "up_trail_graph.hpp"
namespace tg {
// Immutable worker result. Atlas points are never silently linked: exactly one
// provenance entry per drawn graph edge; no geometry at all for bearing mode.
enum class TrailSource {bearing, recorded, estimated};
struct TrailDisplay final : NavPlan {
    TrailSource source{TrailSource::bearing};
    std::vector<TrailKind> provenance;
    bool suggestion{}; // independent official anchor, NOT a connected entry
    double confirmed_m{};
    std::string label;
    void name(std::string_view s) {label=s;anchor_label=label;}
};
// Official sidecar can be verified and read without accessing any raster.
std::vector<NavAnchor> official_nav_anchors(const std::filesystem::path&,std::string_view sha) noexcept;
}

namespace tg {
enum class TrailInk {none,forward,reverse,hint,estimate};
inline TrailInk trail_ink(const TrailDisplay& p,size_t i,double ppm) {
    if(i==0 || i>=p.path.size() || !(ppm>0.)) return TrailInk::none;
    if(p.source==TrailSource::estimated) return TrailInk::estimate;
    if(p.source!=TrailSource::recorded || p.provenance.size()!=p.path.size()-1) return TrailInk::none;
    auto k=p.provenance[i-1];
    if(k==TrailKind::forward) return TrailInk::forward;
    if(k==TrailKind::reverse) return TrailInk::reverse;
    auto a=p.path[i-1],b=p.path[i];auto m=std::hypot(a.x-b.x,a.y-b.y)/ppm;
    if((k==TrailKind::lead && !(m>6. && m<=30.)) || (k==TrailKind::tail && m>45.)) return TrailInk::none;
    return TrailInk::hint;
}
}
