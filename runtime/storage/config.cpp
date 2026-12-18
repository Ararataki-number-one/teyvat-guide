#include "config.hpp"
#include "anchor_policy.hpp"
#include "series.hpp"
#include "progress.hpp"
#include <fstream>
#include <sstream>
#include <unordered_set>
#include <nlohmann/json.hpp>
namespace tg {
namespace {
namespace fs=std::filesystem;
using Json=nlohmann::json;
void check(bool ok,const char *text) {if(!ok) throw std::invalid_argument(text);}
Json read(const fs::path &file) {
    if(!fs::exists(file)) return Json::object();
    check(fs::is_regular_file(fs::symlink_status(file)) && fs::file_size(file)<=65536,
          "config must be a small local JSON file");
    std::ifstream in(file,std::ios::binary);
    std::array<std::unordered_set<std::string>,12> keys;
    auto j=Json::parse(in,[&](int d,Json::parse_event_t e,Json &v){
        check(d>=0 && d<12,"config nesting limit");
        if(e==Json::parse_event_t::object_start) keys[d].clear();
        if(e==Json::parse_event_t::key)
            check(d>0 && keys[d-1].insert(v.get<std::string>()).second,"duplicate configuration field");
        return true;
    });
    check(j.is_object() && (!j.contains("format_version") ||
          (j.at("format_version").is_number_integer() && j.at("format_version")==1)),"unsupported config");
    return j;
}
std::string roi(Rect r) {
    return !r.w?"":std::to_string(r.x)+","+std::to_string(r.y)+","+std::to_string(r.w)+","+std::to_string(r.h);
}
Rect rectangle(const std::string &s) {
    if(s.empty()) return {};
    std::istringstream in(s);
    Rect r;char a,b,c;
    check((in>>r.x>>a>>r.y>>b>>r.w>>c>>r.h) && a==',' && b==',' && c==',' &&
          in.peek()==std::char_traits<char>::eof() && r.fits(16384,16384) &&
          r.w<=2048 && r.h<=2048,"invalid ROI in config");
    return r;
}
}
DemoFiles demo_files(const std::filesystem::path &exe_dir,const std::filesystem::path &local_dir,
                     const std::filesystem::path &import_file,const std::filesystem::path &export_file) {
    check(import_file.empty() && export_file.empty(),"Demo progress is isolated; no import/export in demo mode");
    return {exe_dir/"demo"/"series.json",local_dir/"demo-progress.sqlite"};
}
AutoMarkMode parse_mode(const std::string &v) {
    if(v=="off") return AutoMarkMode::off;
    if(v=="core") return AutoMarkMode::core;
    if(v=="all") return AutoMarkMode::all;
    throw std::invalid_argument("auto_mark_mode must be off, core or all");
}
const char *mode_name(AutoMarkMode v) {
    return v==AutoMarkMode::off?"off":v==AutoMarkMode::core?"core":"all";
}
AutoMarkMode read_auto_choice(const fs::path &file,std::string_view scope) {
    if(scope!=V3_ROUTE_KEYS && scope!=V4_ROUTE_KEYS) return AutoMarkMode::off;
    const auto j=read(file);
    auto rows=j.find("r16_auto_by_set");
    if(rows==j.end() || !rows->is_object()) return AutoMarkMode::off;
    auto choice=rows->find(std::string(scope));
    if(choice==rows->end() || !choice->is_string()) return AutoMarkMode::off;
    const auto &mode=choice->get_ref<const std::string&>();
    return mode=="all"?AutoMarkMode::all:mode=="core"?AutoMarkMode::core:AutoMarkMode::off;
}
void save_auto_choice(const fs::path &file,std::string_view scope,AutoMarkMode mode) {
    check(scope==V3_ROUTE_KEYS || scope==V4_ROUTE_KEYS,"route set is not verified");
    auto j=read(file);
    check(!j.contains("parts") && !j.contains("waypoints") && !j.contains("pins") &&
          !j.contains("teleports") && !j.contains("payload"),"not a preference file");
    auto &rows=j["r16_auto_by_set"];
    if(rows.is_null()) rows=Json::object();
    check(rows.is_object(),"invalid auto-mark preferences");
    rows[std::string(scope)]=mode_name(mode);
    j["format_version"]=1;auto raw=j.dump(2)+"\n";check(raw.size()<=65536,"config too large");atomic_write(file,raw);
}
std::string save_catalog_auto(const fs::path &file,const Series &s,std::string_view expected,AutoMarkMode mode) {
    check(!expected.empty() && s.auto_scope==expected && s.auto_mark_allowed && s.auto_mark_requires_opt_in,
          "route set no longer verified");
    save_auto_choice(file,s.auto_scope,mode);
    return Json{{"auto_scope",s.auto_scope},{"saved_auto_mode",mode_name(mode)}}.dump();
}
SavedConfig load_config(const std::filesystem::path &file) {
    auto j=read(file);
    SavedConfig out;
    auto path=[&](const char *field)->fs::path {
        auto text=j.value(field,"");
        if(text.empty()) return {};
        check(text.size()<=32767 && text.find('\0')==text.npos,"invalid config path");
        auto p=fs::path(reinterpret_cast<const char8_t*>(text.c_str()));
        return fs::absolute(file.parent_path()/p).lexically_normal();
    };
    out.route=path("route");out.map=path("map");
    if(j.contains("default_scale")) {
        auto &v=j.at("default_scale");
        check(v.is_number() && desktop_scale(v.get<double>()),"invalid default_scale in config");
        out.default_scale=v.get<double>();
    }
    out.boxes={rectangle(j.value("roi","")),rectangle(j.value("prompt","")),rectangle(j.value("loot",""))};
    if(out.boxes.map.w) check(out.boxes.map.w==out.boxes.map.h && out.boxes.map.w>=32,
                               "minimap ROI must be square and >=32");
    auto theme=j.value("theme","itto");
    check(theme=="itto" || theme=="minimal","invalid theme");
    if(j.contains("show_other_parts_markers")) {
        check(j.at("show_other_parts_markers").is_boolean(),"invalid marker visibility");
        out.show_other_parts_markers=j.at("show_other_parts_markers").get<bool>();
    }
    if(j.contains("show_official_pins")) {
        check(j.at("show_official_pins").is_boolean(),"invalid official pin visibility");
        out.show_official_pins=j.at("show_official_pins").get<bool>();
    }
    if(j.contains("sound_cue")) {
        check(j.at("sound_cue").is_boolean(),"sound_cue must be boolean");
        out.sound_cue=j.at("sound_cue").get<bool>();
    }
    if(j.contains("hide_completed")) {
        check(j.at("hide_completed").is_boolean(),"invalid completed marker visibility");
        out.hide_completed=j.at("hide_completed").get<bool>();
    }
    if(j.contains("marker_filter") && j.at("marker_filter").is_string())
        out.marker_filter=parse_filter(j.at("marker_filter").get<std::string>());
    auto nav=j.value("nav_mode","up_graph");
    check(nav=="auto" || nav=="gps" || nav=="video" || nav=="up_graph" || nav=="terrain_guess","invalid nav_mode");
    out.navigation_mode=(nav=="gps" || nav=="terrain_guess")?NavigationMode::terrain_guess:nav=="video"?NavigationMode::video:NavigationMode::up_graph;
    auto integer=[&](const char *key,int lo,int hi,int fallback){
        if(!j.contains(key)) return fallback;
        const auto &v=j.at(key);check(v.is_number_integer() && v>=lo && v<=hi,"invalid display preference");
        return v.get<int>();
    };
    out.overlay_opacity=integer("overlay_opacity",60,100,95);
    out.hud_scale=integer("hud_scale",85,115,100);
    out.auto_hide_menus=j.value("auto_hide_menus",true);
    if(j.contains("allow_capture")) {
        check(j.at("allow_capture").is_boolean(),"allow_capture must be boolean");
        out.allow_capture=j.at("allow_capture").get<bool>();
    }
    if(j.contains("show_part_chain")) {
        check(j.at("show_part_chain").is_boolean(),"show_part_chain must be boolean");
        out.show_part_chain=j.at("show_part_chain").get<bool>();
    }
    out.minimal=theme=="minimal";out.mode=parse_mode(j.value("auto_mark_mode","off"));
    return out;
}
void save_display_preferences(const fs::path &file,std::optional<int> opacity,std::optional<int> scale,std::optional<bool> hide,std::optional<bool> chain,std::optional<bool> capture) {
    auto j=read(file);check((opacity || scale || hide || chain || capture) && !j.contains("parts") && !j.contains("waypoints") &&
        !j.contains("pins") && !j.contains("teleports") && !j.contains("payload"),"not a display preference file");
    if(opacity){check(*opacity>=60 && *opacity<=100,"invalid opacity"); j["overlay_opacity"]=*opacity;}
    if(scale){check(*scale>=85 && *scale<=115,"invalid HUD scale"); j["hud_scale"]=*scale;}
    if(chain) j["show_part_chain"]=*chain;
    if(capture) j["allow_capture"]=*capture;
    if(hide) j["auto_hide_menus"]=*hide;
    j["format_version"]=1;auto raw=j.dump(2)+"\n";check(raw.size()<=65536,"config too large");atomic_write(file,raw);
}
void save_r8_preferences(const std::filesystem::path &file,std::optional<bool> other,std::optional<bool> official,std::optional<bool> hide_completed,std::optional<bool> sound_cue) {
    auto j=read(file);
    check((other || official || hide_completed || sound_cue) && !j.contains("parts") && !j.contains("waypoints") && !j.contains("pins") && !j.contains("teleports"),
          "refusing to edit a data file or an empty preference set");
    j["format_version"]=1;
    if(sound_cue) j["sound_cue"]=*sound_cue;
    if(hide_completed) j["hide_completed"]=*hide_completed;
    if(other) j["show_other_parts_markers"]=*other;
    if(official) j["show_official_pins"]=*official;
    auto raw=j.dump(2)+"\n";check(raw.size()<=65536,"config too large");
    atomic_write(file,raw);
}
void save_hide_completed_preference(const std::filesystem::path &file,bool hide) {
    save_r8_preferences(file,std::nullopt,std::nullopt,hide);
}
void save_filter_preference(const std::filesystem::path &file,MarkerFilter filter) {
    auto j=read(file);
    check(!j.contains("parts") && !j.contains("waypoints") && !j.contains("pins") && !j.contains("teleports"),"refusing data file");
    j["format_version"]=1;j["marker_filter"]=std::string(filter_name(filter));
    auto raw=j.dump(2)+"\n";check(raw.size()<=65536,"config too large");atomic_write(file,raw);
}
void save_navigation_mode_preference(const std::filesystem::path &file,NavigationMode mode) {
    auto j=read(file);
    check(!j.contains("parts") && !j.contains("waypoints") && !j.contains("pins") && !j.contains("teleports"),"refusing data file");
    j["format_version"]=1;j["nav_mode"]=std::string(navigation_mode_name(mode));
    auto raw=j.dump(2)+"\n"; check(raw.size()<=65536,"config too large");atomic_write(file,raw);
}
void save_marker_preference(const std::filesystem::path &file,bool enabled) {
    save_r8_preferences(file,enabled,std::nullopt);
}
void save_config(const std::filesystem::path &file,const SavedConfig &s) {
    auto j=read(file);
    check(!j.contains("parts") && !j.contains("waypoints") && !j.contains("pins") && !j.contains("teleports"),"refusing data file");
    auto path=[&](const fs::path &value)->std::string {
        if(value.empty()) return {};
        auto full=fs::absolute(value).lexically_normal();
        auto relative=full.lexically_relative(fs::absolute(file).parent_path().lexically_normal());
        if(!relative.empty() && *relative.begin()!="..") full=relative;
        auto str=full.generic_u8string();
        return {reinterpret_cast<const char*>(str.data()),str.size()};
    };
    if(s.default_scale) {
        check(desktop_scale(s.default_scale),"invalid default_scale");
        j["default_scale"]=s.default_scale;
    }
    j["format_version"]=1;j["route"]=path(s.route);j["map"]=path(s.map);
    check(s.overlay_opacity>=60 && s.overlay_opacity<=100 && s.hud_scale>=85 && s.hud_scale<=115,"invalid display settings");
    j["overlay_opacity"]=s.overlay_opacity;j["hud_scale"]=s.hud_scale;j["auto_hide_menus"]=s.auto_hide_menus;
    j["allow_capture"]=s.allow_capture;j["show_part_chain"]=s.show_part_chain;
    j["roi"]=roi(s.boxes.map);j["prompt"]=roi(s.boxes.prompt);j["loot"]=roi(s.boxes.loot);
    j["show_other_parts_markers"]=s.show_other_parts_markers;
    j["show_official_pins"]=s.show_official_pins;
    j["hide_completed"]=s.hide_completed;j["sound_cue"]=s.sound_cue;
    j["marker_filter"]=std::string(filter_name(s.marker_filter));
    j["nav_mode"]=std::string(navigation_mode_name(s.navigation_mode));
    j["theme"]=s.minimal?"minimal":"itto";j["auto_mark_mode"]=mode_name(s.mode);
    auto raw=j.dump(2)+"\n";check(raw.size()<=65536,"config too large");
    atomic_write(file,raw);
}
}
