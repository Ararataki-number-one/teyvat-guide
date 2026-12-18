#pragma once
#include "app/guidance.hpp"
#include "app/trail_display.hpp"
#include "app/guide_health.hpp"
#include "app/marker_grid.hpp"
#include "theme.hpp"
#include "hud_interaction.hpp"
#include "capture/capture.hpp"
#include <memory>
#include <string>

namespace tg {
struct View {
    HWND game{};
    Layout layout{};
    gt_pose pose{};
    int current{-1};
    double ppm{1};
    bool calibrating{},undo{},auto_mark{};
    Backend backend{Backend::automatic};
    Theme theme{Theme::itto};
    double view_yaw{NAN},view_confidence{};
    bool sleeping{};
    int phase{},completed{},skipped{};
    Feedback feedback{};
    const SeriesNavigation *session{};
    std::uint64_t revision{};
    int proposal{-1},cue_part{},cue_remaining{};
    bool overview{},demo{};
    bool show_other_parts_markers{true};
    const ActiveLeg *leg{};
    const MarkerGrid *markers{};
    AutoMarkMode mode{AutoMarkMode::off};
    WorldView world{},measured_world{}; // display pose and unpredicted authority
    GuideHealth guide{GuideHealth::checking};
    bool show_official_pins{true};
    bool edit_mode{},can_auto{},auto_armed{};
    MarkerFilter marker_filter{MarkerFilter::all};
    int part_page{-1},item_page{-1};
    bool hide_completed{},alt_held{},sound_cue{true};int official_total{};
    bool pinned{},amber{};std::wstring telemetry,status_tip;
    NavigationMode navigation_mode{NavigationMode::up_graph};
    const Point *custom{};int custom_part{-1},custom_index{-1};
    bool gps{},can_nearest{};
    const UpTrailGraph *graph{};
    std::shared_ptr<const TrailDisplay> plan; // immutable snapshot, independent of the worker
    NavCue turn{};
    bool pin_pass{},collapsed{},near_mark{},world_held{},escape{};int opacity{95},hud_scale{100};
    NavXY aim{};
    double remaining_m{};
    size_t first_edge{1};NavXY first_point{};
    bool show_part_chain{true},capture_preference{},capture_eligible{};
    bool allow_capture{false}; // positive presentation permission after a verified HWND-scoped WGC frame
};
class RoiPreview {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    RoiPreview();
    ~RoiPreview();
    bool show(HWND game,Layout boxes);
    void hide();
};
struct HudClick {
    HudAction action{}; std::uint64_t revision{};
    int part{-1},index{-1},old_state{-1};
    std::string route_key,official_map,official_pin;
    int official_old{-1};
    bool projected{};float pin_x{},pin_y{};std::uint64_t world_epoch{};
};
struct OverlayDiag { int p{},c{},k{},w{};std::uint64_t ok{},drop{}; };
class Overlay {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    explicit Overlay(const Route &route);
    ~Overlay();
    void show(const View &view);
    void hide();
    void release();
    std::optional<HudClick> take_click();
    bool finishing() const;
    void inspect(const HudClick&,int layer);
    void dismiss_spot();
    void toggle_drawer();
    OverlayDiag diagnostics() const;
};
} // namespace tg
