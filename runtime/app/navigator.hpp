#pragma once
#include "storage/route.hpp"
#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
namespace tg {
enum class NavigationMode { up_graph,terrain_guess,video, automatic=up_graph,gps=terrain_guess };
constexpr std::string_view navigation_mode_name(NavigationMode m) {
    return m==NavigationMode::terrain_guess?"terrain_guess":m==NavigationMode::video?"video":"up_graph";
}
struct NavXY { double x{},y{}; bool operator==(const NavXY&) const=default; };
enum class NavStatus {ready,no_fix,no_grid,invalid,no_path,budget};
enum class NavTurn {straight,slight_left,slight_right,left,right,uturn,arrive};
struct NavCue { NavTurn turn{NavTurn::straight}; double meters{}; };
struct NavPlan {
    NavStatus status{NavStatus::no_grid};
    std::vector<NavXY> path; // Never a line across the teleport; starts at chosen anchor or measured live.
    bool teleport{},video_anchor{};
    NavXY anchor{};
    std::string_view anchor_label; // borrows from loaded anchors or supplied stable route
    double meters{},anchor_walk_m{},saved_m{}; // saved_m only for measured comparisons; -1 = unknown
    int raw_steps{},pulled_vertices{}; // chosen walk before string-pulling / before rounding
    int expansions{}; // total expanded by this plan
};
struct NavAnchor {NavXY point;std::uint64_t id{};std::string label,kind;};
class Navigator {
    struct Impl;
    std::unique_ptr<Impl> p_;
    NavPlan result_;
public:
    static constexpr int budget=28000;
    Navigator();
    ~Navigator();
    Navigator(const Navigator&)=delete;
    bool load(const std::filesystem::path& grid,const std::filesystem::path& anchors,std::string_view verified_sha) noexcept;
    bool ready() const;
    std::span<const NavAnchor> anchors() const;
    // Surface atlas only. Caller verifies target/pose layer and realm and freshness.
    const NavPlan& plan(std::optional<NavXY> live,NavXY target,double pixels_per_meter,const Teleport* video_anchor=nullptr);
    // Test/diagnostic: evaluate an actual world-space segment against the loaded cells.
    bool clear_segment(NavXY a,NavXY b) const;
};
NavTurn nav_turn(double degrees); // clockwise positive (map y increases downward)
double nav_deviation(std::span<const NavXY>,NavXY live,double ppm);
NavXY nav_lookahead(std::span<const NavXY>,NavXY live,double ppm,double ahead_m=22.);
NavCue nav_cue(std::span<const NavXY>,NavXY live,double ppm);
inline bool nav_needs_reroute(std::span<const NavXY> path,NavXY live,NavXY last,double ppm) {
    return ppm>0 && (nav_deviation(path,live,ppm)>6. || std::hypot(live.x-last.x,live.y-last.y)>=10.*ppm);
}
}
