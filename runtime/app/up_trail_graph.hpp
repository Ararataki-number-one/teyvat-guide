#pragma once
#include "navigator.hpp"
#include "storage/series.hpp"

namespace tg {
// Only forward follows the recorded direction. Reverse reuses its geometry
// but not its traversal proof. All nonzero connectors are explicitly inferred.
enum class TrailKind { forward, reverse, junction, anchor, lead, tail };
struct UpTrailLeg { NavXY a{},b{}; TrailKind kind{}; };
struct UpTrailPlan {
    std::vector<UpTrailLeg> legs;
    bool reached{},teleport{};
    const Teleport* anchor{}; // borrowed from immutable, verified Series
    double meters{},confirmed_m{},saved_m{-1.},weighted_walk{};
};
struct UpTrailStats {
    int parts{},waypoints{},point_nodes{},anchor_nodes{},forward_edges{},reverse_edges{};
    int junctions{},cross_part_junctions{},anchor_links{},components{};
    double recorded_m{};
    bool budget_exceeded{};
    int nodes() const {return waypoints+point_nodes+anchor_nodes;}
};
class UpTrailGraph {
    struct Impl;
    std::unique_ptr<Impl> p_;
public:
    // Series and its routes must outlive graph; immutable after verification.
    UpTrailGraph(const Series&,double pixels_per_meter);
    ~UpTrailGraph();
    UpTrailGraph(const UpTrailGraph&)=delete;
    const UpTrailStats& stats() const;
    static bool valid_forward(const Waypoint&,const Waypoint&,double ppm);
    // Coverage, component and reachability only inspect immutable geometry.
    bool on_trail(const Point&,int part_index) const;
    int live_component(const Waypoint&) const;
    bool reachable(const Point&,int part_index,int live_component) const;
    // Single solver thread; result reused until next call. -1 = official pin
    // from verified atlas; caller supplies only a fresh, space-qualified live fix.
    const UpTrailPlan& plan(const Waypoint* live,const Point& target,int part_index);
};
}
