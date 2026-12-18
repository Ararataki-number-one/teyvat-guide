#pragma once
#include "../kinds.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <iterator>

namespace tg::hud {
// File names and kind-to-slot mapping are fixed; route data never supplies an artwork path.
enum class MapIcon : unsigned {chest,oculus,investigate,wingdrop,button,blueprint,mora,spincrystal,teleport,count};
inline constexpr std::array<const wchar_t*,unsigned(MapIcon::count)> map_icon_files{
    L"pin_chest.png",L"pin_oculus.png",L"pin_investigate.png",L"pin_wingdrop.png",
    L"pin_button.png",L"pin_blueprint.png",L"pin_mora.png",L"pin_spincrystal.png",L"pin_teleport.png"};
constexpr MapIcon map_icon_slot(Kind k,bool teleport=false) {
    return teleport?MapIcon::teleport:k>=Kind::chest && k<=Kind::spincrystal?MapIcon(int(k)-int(Kind::chest)):MapIcon::count;
}
inline constexpr size_t map_icon_limit=64*1024;
inline bool map_icon_png(std::span<const std::uint8_t> data) {
    // Signature + the complete IHDR chunk, including its CRC: 64x64, RGBA8,
    // standard compression/filtering, not interlaced. WIC validates the image body.
    static constexpr std::uint8_t header[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,
                                          0,0,0,64,0,0,0,64,8,6,0,0,0,170,105,113,222};
    return data.size()>sizeof(header) && data.size()<=map_icon_limit &&
           std::equal(std::begin(header),std::end(header),data.begin());
}
enum class PinRole {focus,route,other,official,teleport};
inline float world_pin_radius(PinRole role,float dpi,double scale) {
    dpi=std::clamp(dpi,1.f,2.25f);
    const float z=float(std::pow(std::max(.8,scale),.18));
    if(role==PinRole::focus) return std::clamp(13.5f*dpi,14.f,22.f);
    if(role==PinRole::official) return std::clamp(8.5f*dpi/z,8.5f,13.5f);
    const float r=std::clamp(10.5f*dpi/z,11.f,17.f);
    return role==PinRole::other?.84f*r:r;
}
struct PinInk {
    float r{},stroke{},halo_r{},hover_r{},skip_r{},badge_r{},badge_xy{};
    float art_alpha{},ink_radius{},opaque_radius{};
    float shadow_far_r{},shadow_near_r{},outer_halo_r{};
};
inline PinInk pin_ink(PinRole role,float radius,int state,bool hot,float phase) {
    PinInk m;
    m.r=radius*(hot?1.24f:1.f);
    m.stroke=role==PinRole::focus?2.2f:role==PinRole::official?1.25f:role==PinRole::other?1.4f:1.8f;
    m.art_alpha=state==1?.36f:1.f;
    m.shadow_far_r=m.r+2.6f; m.shadow_near_r=m.r+1.1f;
    // Include shifted shadows, both pulse strokes, the tip and the off-centre stamp.
    float extent=m.shadow_far_r+2.2f;
    if(role==PinRole::focus) {
        float t=std::clamp(phase,0.f,1.f);
        m.halo_r=m.r+2.f+3.f*t;
        m.outer_halo_r=m.halo_r+3.5f;
        extent=std::max({extent,m.r+9.f,m.outer_halo_r+.6f});
    }
    if(hot) {m.hover_r=m.r+2.f;extent=std::max(extent,m.hover_r+1.2f);}
    if(state==2) {m.skip_r=m.r+1.6f;extent=std::max(extent,m.skip_r+.85f);}
    if(state==1) {
        m.badge_r=std::max(3.f,m.r*.32f);m.badge_xy=m.r*.68f;
        extent=std::max(extent,std::hypot(m.badge_xy,m.badge_xy)+m.badge_r+.65f);
    }
    m.ink_radius=extent+1.f;
    // The opaque focus/anchor interior can occlude an underlying glyph. Never
    // count an AA rim, translucent fill, completion stamp, or halo as occlusion.
    m.opaque_radius=state!=1 && (role==PinRole::focus || role==PinRole::teleport)?std::max(0.f,m.r-1.f):0.f;
    return m;
}
inline bool route_over_official(double dx,double dy) { return dx*dx+dy*dy<=64.; }
}
