#pragma once
#include "overlay/hud_interaction.hpp"
#include "navigation.hpp"
#include "tracking_feedback.hpp"
#include "storage/catalog.hpp"
#include "capture/capture.hpp"
#include <memory>

namespace tg {
struct Settings : PackageRequest {
    std::filesystem::path config,import_file,export_file,diag_log;
    bool recover_config{},force_open{},save_auto_only{};
    std::string expected_auto_scope;
    HWND demo_hwnd{};
    std::wstring title;
    double scale{1},rotation{},cli_scale{},config_scale{};
    std::wstring stop_token;
    int layer{-1};
    Layout boxes;
    Backend backend{Backend::automatic};
    Theme theme{Theme::itto};
    Model detector{Model::builtin()};
    AutoMarkMode mode{AutoMarkMode::off},saved_mode{AutoMarkMode::off};
    bool calibrate{},preview_only{},explicit_mode{};
    bool show_other_parts_markers{true};
    bool show_official_pins{true};
    bool hide_completed{},sound_cue{true};
    NavigationMode navigation_mode{NavigationMode::up_graph};
    MarkerFilter marker_filter{MarkerFilter::all};

    int overlay_opacity{95},hud_scale{100};bool auto_hide_menus{true};
    bool batch() const {return command() || !import_file.empty() || !export_file.empty();}
};
struct TrackerCloser {void operator()(gt_tracker *p) const {gt_close(p);}};
using Tracker=std::unique_ptr<gt_tracker,TrackerCloser>;
Tracker open_tracker(const Settings &settings);
constexpr UINT mark_message=WM_APP+12,warning_message=WM_APP+13,world_wake_message=WM_APP+14;
class Pipeline {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    Pipeline(HWND messages,const Settings &settings,const Route &route,double ppm);
    ~Pipeline();
    void activate(HWND game,Layout boxes);
    void target(const Route &route,int index,AutoMarkMode mode);
    Fix snapshot() const;
    bool request_locator(HWND game);
    void cancel_locator();
    bool locator_busy() const;
    std::optional<Rect> take_locator(HWND game,int w,int h);
    Backend backend() const;
    CaptureHealth capture_health() const;
    CaptureDiagnostic capture_diagnostic() const;
    TrackingStatus tracking_status(double now) const;
    bool consume_world_wake() noexcept;
    bool auxiliary_armed(const Route&,int,const Fix&,double now) const;
    Fix confirmed_fix(const Route &route,int index,std::uint64_t revision) const;
};
} // namespace tg
