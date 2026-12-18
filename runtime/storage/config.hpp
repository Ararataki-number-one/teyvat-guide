#pragma once
#include "overlay/hud_interaction.hpp"
#include "detector/detector.hpp"
#include "app/navigator.hpp"
#include <filesystem>
#include <string>
#include <string_view>
#include <optional>

namespace tg {
struct SavedConfig {
    std::filesystem::path route,map;
    Layout boxes{};
    bool minimal{};
    AutoMarkMode mode{AutoMarkMode::off};
    double default_scale{}; // zero denotes absent, never a valid input value
    bool show_other_parts_markers{true},show_official_pins{true};
    MarkerFilter marker_filter{MarkerFilter::all};
    bool hide_completed{},sound_cue{true};
    NavigationMode navigation_mode{NavigationMode::up_graph};
    int overlay_opacity{95},hud_scale{100};bool auto_hide_menus{true};
    bool allow_capture{},show_part_chain{true};

};
// Deliberately returns only display preferences, not paths, progress or capture history.
inline std::string display_status_json(const SavedConfig &s) {
    return "{\"overlay_opacity\":"+std::to_string(s.overlay_opacity)+",\"hud_scale\":"+std::to_string(s.hud_scale)+
        ",\"auto_hide_menus\":"+(s.auto_hide_menus?"true":"false")+",\"show_part_chain\":"+(s.show_part_chain?"true":"false")+
        ",\"allow_capture\":"+(s.allow_capture?"true":"false")+"}\n";
}
void save_display_preferences(const std::filesystem::path&,std::optional<int>,std::optional<int>,std::optional<bool>,std::optional<bool> chain={},std::optional<bool> capture={});
struct Series;
std::string save_catalog_auto(const std::filesystem::path&,const Series&,std::string_view expected,AutoMarkMode);
AutoMarkMode read_auto_choice(const std::filesystem::path&,std::string_view verified_scope);
void save_auto_choice(const std::filesystem::path&,std::string_view verified_scope,AutoMarkMode);
// Legacy launch gate: consent is not inferred from an older
// config.json or transferred when switching to a different package.
inline AutoMarkMode launch_mode(bool allowed,bool require_opt_in,AutoMarkMode requested,
                                bool explicit_mode) {
    return allowed && (!require_opt_in || explicit_mode)?requested:AutoMarkMode::off;
}
inline bool desktop_scale(double v) {return v>=.125 && v<=4.63;}
inline double preferred_scale(double cli,double config,double series) {
    return cli?cli:config?config:series?series:1.;
}
inline bool stop_token_valid(std::wstring_view token) {
    if(token.size()!=32) return false;
    for(auto c:token)
        if(!((c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f'))) return false;
    return true;
}
struct DemoFiles {std::filesystem::path route,progress;};
DemoFiles demo_files(const std::filesystem::path &exe_dir,const std::filesystem::path &local_dir,
                     const std::filesystem::path &import_file,const std::filesystem::path &export_file);
AutoMarkMode parse_mode(const std::string&);
const char *mode_name(AutoMarkMode);
inline bool marker_choice(std::wstring_view arg) {
    if(arg==L"on") return true;
    if(arg==L"off") return false;
    throw std::invalid_argument("marker visibility must be on or off");
}
// Standalone launcher preference edit. No map, route, progress or mode changes.
void save_marker_preference(const std::filesystem::path&,bool);
void save_r8_preferences(const std::filesystem::path&,std::optional<bool> other,std::optional<bool> official,
                         std::optional<bool> hide_completed={},std::optional<bool> sound_cue={});
void save_hide_completed_preference(const std::filesystem::path&,bool);
void save_navigation_mode_preference(const std::filesystem::path&,NavigationMode);
void save_filter_preference(const std::filesystem::path&,MarkerFilter);
SavedConfig load_config(const std::filesystem::path&);
void save_config(const std::filesystem::path&,const SavedConfig&);
}
