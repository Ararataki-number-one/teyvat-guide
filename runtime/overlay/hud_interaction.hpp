#pragma once
#include "flagship_ux.hpp"
#include "detector/detector.hpp"
#include "app/navigator.hpp"
#include <algorithm>
#include <cmath>
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace tg {
// Persist the ASCII names, never the localized label or enum ordinal.
enum class MarkerFilter {all,current_part,chest,oculus,wingdrop,mora};
inline constexpr std::array<std::string_view,6> marker_names{"all","current_part","chest","oculus","wingdrop","mora"};
inline constexpr std::array<std::wstring_view,6> marker_labels{L"全部",L"仅本P",L"宝箱",L"冰神瞳",L"影生翼滴",L"摩拉"};
constexpr std::string_view filter_name(MarkerFilter f) {
    auto i=std::size_t(f);return marker_names[i<marker_names.size()?i:0];
}
constexpr std::wstring_view filter_label(MarkerFilter f) {
    auto i=std::size_t(f);return marker_labels[i<marker_labels.size()?i:0];
}
constexpr MarkerFilter parse_filter(std::string_view s) {
    for(std::size_t i=0;i<marker_names.size();++i) if(s==marker_names[i]) return MarkerFilter(i);
    return MarkerFilter::all;
}
constexpr MarkerFilter next_filter(MarkerFilter f) {
    return MarkerFilter((std::size_t(f)+1)%marker_names.size());
}
// Applies AFTER eligibility by layer, space and atlas, before draw/aggregation.
// A read-only source has no route identity; negative sentinels never match the focus.
constexpr bool filter_allows(MarkerFilter f,Kind k,bool is_current_part,bool is_current_target) {
    if(is_current_target) return true;
    switch(f) {
        case MarkerFilter::current_part:return is_current_part;
        case MarkerFilter::chest:return k==Kind::chest;
        case MarkerFilter::oculus:return k==Kind::oculus;
        case MarkerFilter::wingdrop:return k==Kind::wingdrop;
        case MarkerFilter::mora:return k==Kind::mora;
        default:return true;
    }
}

constexpr bool show_marker(MarkerFilter f,Kind k,int part,int index,int current_part,int current_index) {
    const bool local=part>=0 && part==current_part;
    return filter_allows(f,k,local,local && index>=0 && index==current_index);
}

enum class HudActionKind {none,mark,skip,undo,toggle_overview,next_part,prev_item,next_item,cycle_filter,set_filter,
                          toggle_official_pins,toggle_other_parts,cycle_auto_mark,select_part,jump_item,
                          toggle_item_done,page_prev,page_next,close_overview,toggle_official_pin_done,toggle_hide_completed,accept_proposal,accept_next_part,toggle_sound_cue,nav_official,nearest,cycle_nav,end_free,pin_controls,calibrate_roi,pin_passthrough,inspect_pin,toggle_map_drawer,close_spot_card,
                          toggle_part_chain,toggle_allow_capture,open_video_timestamp,
                          drawer_toggle=toggle_map_drawer,card_close=close_spot_card};
struct HudAction {
    HudActionKind kind{};int part{-1},index{-1};MarkerFilter filter{MarkerFilter::all};
    std::string_view official_id{}; // canonical decimal from immutable marker data (never a route ordinal)
    bool operator==(const HudAction&) const=default;
};
struct ButtonRect {
    float x{},y{},w{},h{};HudAction action{};std::wstring label;bool active{},enabled{true};
    Kind icon_kind{Kind::other};bool show_icon{},primary{};
};
// Transform a painted logical action, clipping first to its emitting layer and
// then to the client. A control entirely below a short card is not clickable.
struct ClippedActionBox {
    float l,t,r,b;
    constexpr bool visible() const {return l<r && t<b;}
};
enum class PinPress {hover,left,right,middle,alt_left};
enum class PinGesture {ignore,toggle,navigate,hover};
constexpr PinGesture pin_gesture(PinPress p) {
    switch(p){case PinPress::right:return PinGesture::toggle;
              case PinPress::alt_left:case PinPress::middle:return PinGesture::navigate;
              case PinPress::hover:return PinGesture::hover;default:return PinGesture::ignore;}
}
// R17 chrome intents are distinct from the frozen legacy gesture API above.
enum class PinIntent {ignore,inspect,toggle,navigate,hover};
constexpr PinIntent pin_intent(PinPress p) {
    switch(p){case PinPress::right:return PinIntent::toggle;
    case PinPress::middle:case PinPress::alt_left:return PinIntent::navigate;
    case PinPress::left:return PinIntent::inspect;case PinPress::hover:return PinIntent::hover;default:return PinIntent::ignore;}
}
constexpr int pin_hit_radius(float physical_dpi_scale) {
    return std::clamp(int(11*physical_dpi_scale+.5f),11,18);
}
constexpr bool spot_card_anchor_valid(float ax,float ay,float x,float y,float max_drift=22.f) {
    const double dx=double(x)-ax,dy=double(y)-ay;return max_drift>=0 && dx*dx+dy*dy<=double(max_drift)*max_drift;
}
// Exclusive integer row bounds for an inclusive physical hit circle.
inline std::pair<int,int> pin_disk_row(float cx,float cy,int y,int radius) {
    const double dy=y-double(cy),r2=double(radius)*radius;
    if(dy*dy>r2) return {0,0};
    const auto dx=std::sqrt(std::max(0.,r2-dy*dy));
    return {int(std::ceil(cx-dx)),int(std::floor(cx+dx))+1};
}
struct SelectedPin {
    int part{-1},index{-1},layer{-1}; std::string official_id;
    float anchor_x{},anchor_y{}; // immutable opening projection, never rebased
    bool matches(int p,int i,std::string_view id) const {return part==p && index==i && official_id==id;}
    bool stays(float x,float y,int current_layer) const {
        return current_layer==layer && spot_card_anchor_valid(anchor_x,anchor_y,x,y);
    }
};
// Prefer clear space to either side. Keep the card on-screen without
// turning the card itself into another input surface. The first fit also
// keeps the glyph available when near the bottom-right of the screen.
inline ClippedActionBox hover_card_box(float px,float py,int width,int height,bool thumbnail){
    if(width<=0 || height<=0)return {};
    const float w=std::min(370.f,float(width)),h=std::min(thumbnail?170.f:78.f,float(height));
    float x=std::clamp(px+16,0.f,width-w),y=std::clamp(py+16,0.f,height-h);
    if(x<=px+11 && y<=py+11) {
        if(py>=h+15)y=py-h-15;
        else if(px>=w+15)x=px-w-15;
    }
    return {x,y,x+w,y+h};
}
constexpr ClippedActionBox clipped_button(const ButtonRect &button,float sx,float sy,
                                         int dx,int dy,int lw,int lh,int cw,int ch) {
    return {std::max({0.f,float(dx),dx+button.x*sx}),
            std::max({0.f,float(dy),dy+button.y*sy}),
            std::min({float(cw),float(dx+lw),dx+(button.x+button.w)*sx}),
            std::min({float(ch),float(dy+lh),dy+(button.y+button.h)*sy})};
}
struct HudControls {
    NavigationMode navigation_mode{NavigationMode::up_graph}; bool free{},can_nearest{},pinned{};
    MarkerFilter filter{};AutoMarkMode mode{AutoMarkMode::off};
    bool official{true},other{true},can_mark{},can_undo{},can_prev{},can_next{},can_part{};
    bool part_prev{},part_next{},item_prev{},item_next{},can_auto{true},hide_completed{},sound_cue{true};
    bool chain{true},capture{},can_capture{true};
};
inline std::wstring nav_label(NavigationMode m) {
    return m==NavigationMode::video?L"当前 P 原轨迹":m==NavigationMode::terrain_guess?L"地形估算·试验":L"攻略主实录";
}
inline HudAction hit_button(std::span<const ButtonRect> buttons,float x,float y) {
    // Same paint order as the renderer. Half-open bounds leave gaps passive.
    for(auto it=buttons.rbegin();it!=buttons.rend();++it) {
        const auto &b=*it;
        if(x>=b.x && y>=b.y && x<b.x+b.w && y<b.y+b.h)
            return b.enabled?b.action:HudAction{};
    }
    return {};
}
// Coordinates in logical units on the expanded compact-strip surface.
inline std::vector<ButtonRect> strip_buttons(const HudControls &c) {
    using A=HudActionKind;
    return {{7,46,88,34,{A::mark},L"✓ 标记",false,c.can_mark},
            {99,46,55,34,{A::skip},L"跳过",false,c.can_mark},
            {158,46,55,34,{A::undo},L"撤销",false,c.can_undo},
            {217,46,55,34,{A::toggle_overview},L"手账"},
            {276,46,55,34,{A::next_part},L"换集",false,c.can_part},
            {335,46,107,34,{A::cycle_auto_mark},L"自动",c.mode!=AutoMarkMode::off,c.can_auto},
            {446,46,80,34,{A::nearest},L"最近导航",false,c.can_nearest},
            {530,46,80,34,{A::pin_controls},c.pinned?L"恢复穿透":L"固定按钮",c.pinned},
            {614,46,83,34,{A::calibrate_roi},L"自动校准"}};
}
// Standalone 268x120 logical nav region; translate this group as a unit.
inline std::vector<ButtonRect> nav_buttons(const HudControls &c) {
    using A=HudActionKind;
    std::vector<ButtonRect> b{{5,3,126,34,{A::prev_item},L"◀ 上一个",false,c.can_prev},
            {137,3,126,34,{A::next_item},L"下一个 ▶",false,c.can_next},
            {5,39,126,34,{A::cycle_filter},L"筛选: "+std::wstring(filter_label(c.filter)),true},
            {137,39,126,34,{A::toggle_hide_completed},L"藏已清",c.hide_completed},
            {5,75,88,34,{A::toggle_official_pins},L"官方点位",c.official},
            {97,75,88,34,{A::toggle_other_parts},L"其他分P",c.other},
            {189,75,74,34,{A::toggle_sound_cue},L"音效",c.sound_cue},
            {5,111,126,34,{A::cycle_nav},nav_label(c.navigation_mode),true},
            {137,111,126,34,{A::nearest},L"最近导航",false,c.can_nearest}};
    if(c.free) b.push_back({5,147,258,34,{A::end_free},L"结束自由导航"});
    float y=c.free?185.f:147.f;
    b.push_back({5,y,126,34,{A::pin_controls},c.pinned?L"恢复穿透":L"固定按钮",c.pinned});
    b.push_back({137,y,126,34,{A::calibrate_roi},L"自动校准"});
    return b;
}
// Coordinates are physical client pixels for the map surface. Common scale
// keeps text and hit rectangles together at narrow resolutions.
inline std::vector<ButtonRect> map_toolbar(float width,float height,const HudControls &c) {
    using A=HudActionKind;
    if(!(width>0 && height>0)) return {};
    float s=std::min({1.5f,width/1110.f,height/360.f});
    const std::array<float,11> widths{62,78,62,75,97,62,103,113,92,100,102};
    constexpr float total=986; // widths plus nine four-unit gaps
    float x=(width-s*total)*.5f,top=std::min(52*s,height-34*s);
    std::vector<ButtonRect> out;out.reserve(widths.size());
    for(std::size_t i=0;i<widths.size();++i) {
        ButtonRect b{x,top,widths[i]*s,34*s,{},L""};
        if(i<6) {
            b.action={A::set_filter,-1,-1,MarkerFilter(i)};
            b.label=filter_label(MarkerFilter(i));b.active=c.filter==MarkerFilter(i);
        } else if(i==6) {b.action={A::toggle_official_pins};b.label=L"官方补充";b.active=c.official;}
        else if(i==7) {b.action={A::mark};b.label=L"✓ 标完当前";b.enabled=c.can_mark;}
        else if(i==8) {b.action={A::skip};b.label=L"▷ 跳过";b.enabled=c.can_mark;}
        else if(i==9) {b.action={A::toggle_hide_completed};b.label=L"藏已清";b.active=c.hide_completed;}
        else {b.action={A::nearest};b.label=L"最近导航";b.enabled=c.can_nearest;}
        out.push_back(std::move(b));x+=(widths[i]+4)*s;
    }
    if(c.free) out.push_back({(width-140*s)*.5f,top+38*s,140*s,34*s,{A::end_free},L"结束自由导航"});
    return out;
}
inline void map_edit_controls(std::vector<ButtonRect> &buttons,float width,float height,const HudControls &c) {
    const float s=std::min({1.5f,width/1110.f,height/360.f});
    float y=buttons.empty()?52*s:buttons.back().y+buttons.back().h+4*s;
    buttons.push_back({width/2-132*s,y,128*s,34*s,{HudActionKind::pin_controls},c.pinned?L"恢复穿透":L"固定按钮",c.pinned});
    buttons.push_back({width/2+4*s,y,128*s,34*s,{HudActionKind::calibrate_roi},L"自动校准"});
}
// Geometry is physical client pixels throughout. One ButtonRect feeds the paint
// pass, Win32 region and hit resolver; passive frames have no HWND footprint.
using UiBox=ClippedActionBox;
constexpr bool overlaps(UiBox a,UiBox b) {
    return a.visible() && b.visible() && a.l<b.r && b.l<a.r && a.t<b.b && b.t<a.b;
}
constexpr UiBox extent(const ButtonRect &b) {return {b.x,b.y,b.x+b.w,b.y+b.h};}
struct MapDrawerLayout {
    UiBox panel{},pill{};
    float s{},safe_top{},header_bottom{},filter_title_y{},layer_title_y{},action_title_y{},edit_title_y{};
    bool collapsed{},open{};
    std::vector<ButtonRect> buttons;
};
constexpr float world_top_safe(float w,float h) {return h>=1200 && w>0 && w/h<=1.65f?54.f:14.f;}
inline UiBox world_top_pill_box(float w,float h,float dpi) {
    const float s=std::min({dpi,w/1120.f,(h-world_top_safe(w,h)-12.f)/450.f});
    const float pw=std::max(0.f,std::min({600*s,w-2*(258*s+8),w-16}));
    return {(w-pw)/2,world_top_safe(w,h),(w+pw)/2,world_top_safe(w,h)+38*s};
}
inline MapDrawerLayout map_drawer(float w,float h,float dpi,const HudControls &c,bool collapsed,bool edit,bool pass,bool flagship=false) {
    using A=HudActionKind;
    MapDrawerLayout f; if(w<128 || h<120 || !(dpi>0))return f;
    f.safe_top=world_top_safe(w,h);
    float s=f.s=std::min({dpi,w/1120.f,(h-f.safe_top-12.f)/450.f});
    f.pill=world_top_pill_box(w,h,s);
    f.collapsed=collapsed;f.open=!collapsed;
    float x=(collapsed?12:14)*s,y=f.safe_top+(collapsed?8:4)*s;
    const float extra=flagship?34.f:0.f;
    f.header_bottom=y+42*s;f.filter_title_y=y+44*s;f.layer_title_y=y+166*s;f.action_title_y=y+(258+extra)*s;f.edit_title_y=y+(350+extra)*s;
    if(collapsed) {
        f.panel={x,y,x+46*s,y+104*s};
        f.buttons.push_back({x,y,46*s,104*s,{A::drawer_toggle},L"▶ 筛选"});return f;
    }
    f.panel={x,y,x+236*s,y+((edit?400:360)+extra)*s};
    auto add=[&](float l,float t,float width,float height,HudAction a,std::wstring label,bool active=false,bool enabled=true,
                 Kind icon=Kind::other,bool illustrated=false,bool primary=false) {
        f.buttons.push_back({x+l*s,y+t*s,width*s,height*s,a,std::move(label),active,enabled,icon,illustrated,primary});
    };
    add(196,8,32,32,{A::drawer_toggle},L"◀");
    const std::array<Kind,6> icons{Kind::other,Kind::other,Kind::chest,Kind::oculus,Kind::wingdrop,Kind::mora};
    for(int i=0;i<6;++i) add(8+(i%2)*112,61+(i/2)*34,108,30,{A::set_filter,-1,-1,MarkerFilter(i)},
        std::wstring(marker_labels[i]),c.filter==MarkerFilter(i),true,icons[i],i>=2);
    add(8,187,108,30,{A::toggle_official_pins},L"官方点位",c.official);
    add(120,187,108,30,{A::toggle_other_parts},L"其他分P",c.other);
    add(8,221,108,30,{A::toggle_hide_completed},L"隐藏已清",c.hide_completed);
    add(120,221,108,30,{A::pin_passthrough},L"穿透点位",pass);
    if(flagship){
        add(8,255,108,30,{A::toggle_part_chain},L"本P串线",c.chain);
        add(120,255,108,30,{A::toggle_allow_capture},L"截图可见",c.capture,c.can_capture);
    }
    add(8,279+extra,108,32,{A::mark},L"✓ 标完当前",false,c.can_mark,Kind::other,false,true);
    add(120,279+extra,108,32,{A::skip},L"▷ 跳过当前",false,c.can_mark && !c.free);
    add(8,315+extra,108,32,{c.free?A::end_free:A::nearest},c.free?L"✕ 结束自由":L"最近导航",false,c.free || c.can_nearest);
    add(120,315+extra,108,32,{A::toggle_overview},L"荒泷手账");
    if(edit) {add(8,358+extra,108,30,{A::pin_controls},c.pinned?L"恢复穿透":L"固定按钮",c.pinned);
        add(120,358+extra,108,30,{A::calibrate_roi},L"自动校准");}
    return f;
}
struct SpotCardLayout {UiBox box{}; std::vector<ButtonRect> buttons=std::vector<ButtonRect>(3);float s{};};
// Logical art coordinates shared by the painter and hit geometry. A hint
// occupies exactly two 19-DIP lines; the divider never touches either CTA.
struct SpotCardMetrics {
    float h,hint_top;
    static constexpr float hint_h=38,cta_h=32,bottom_pad=10,divider_gap=10;
    constexpr float cta_top() const {return h-bottom_pad-cta_h;}
    constexpr float divider() const {return cta_top()-divider_gap;}
};
constexpr SpotCardMetrics spot_metrics(bool thumb) {return thumb?SpotCardMetrics{314,199}:SpotCardMetrics{162,52};}
inline SpotCardLayout spot_card_layout(float px,float py,float w,float h,const MapDrawerLayout &f,bool thumb,
                                 HudAction toggle,HudAction nav,bool done,bool has_video=false,std::wstring video_label={}) {
    SpotCardLayout out;
    const float s=f.s; if(!(s>0) || w<100 || h<100) return out;
    const auto metrics=spot_metrics(thumb);
    const bool video=has_video && toggle.part>=0 && toggle.index>=0 && toggle.official_id.empty();
    const float cw=std::min(312*s,w-20),ch=(metrics.h+(video?38:0))*s;
    const float xl=8,yl=std::max(8.f,f.safe_top),xr=w-cw-8,yb=h-ch-8,gap=20;
    if(xr<xl || yb<yl) return out;
    const UiBox anchor{px-gap,py-gap,px+gap,py+gap};
    auto attempt=[&](float l,float t) {
        float x=std::clamp(l,xl,xr),y=std::clamp(t,yl,yb);
        UiBox b{x,y,x+cw,y+ch};
        if(overlaps(b,anchor) || overlaps(b,f.panel) || overlaps(b,f.pill)) return false;
        out.box=b;return true;
    };
    // Align right/left first, then above/below. Edge fallbacks slide past
    // drawer or status rather than covering a neighboring control.
    const float xs[]={px+gap,px-gap-cw,px-cw*.5f,f.panel.r+8,xl,xr};
    const float ys[]={py-ch*.5f,py-gap-ch,py+gap,f.pill.b+8,f.panel.b+8,yl,yb};
    if(!attempt(xs[0],ys[0]) && !attempt(xs[1],ys[0]) &&
       !attempt(xs[2],ys[1]) && !attempt(xs[2],ys[2])) {
        for(float y:ys){for(float x:xs)if(attempt(x,y))break;if(out.box.visible())break;}
    }
    if(!out.box.visible())return out;
    auto b=out.box;out.s=s;
    out.buttons={ButtonRect{b.r-36*s,b.t+6*s,29*s,29*s,{HudActionKind::card_close},L"×"},
                 ButtonRect{b.l+12*s,b.t+metrics.cta_top()*s,151*s,metrics.cta_h*s,toggle,done?L"↺ 恢复未收集":L"✓ 标记已收集",false,true,Kind::other,false,true},
                 ButtonRect{b.l+171*s,b.t+metrics.cta_top()*s,(cw/s-183)*s,metrics.cta_h*s,nav,L"导航到这里"}};
    if(video)out.buttons.push_back({b.l+12*s,b.t+(metrics.cta_top()+38)*s,cw-24*s,metrics.cta_h*s,
        {HudActionKind::open_video_timestamp,toggle.part,toggle.index},video_label.empty()?L"▶ 跳转影月月攻略":std::move(video_label)});
    return out;
}
inline SpotCardLayout spot_card_layout(float px,float py,int width,int height,float dpi,bool has_thumb,
                                      int part,int index,std::string_view official_id,int state,bool can_nav,bool has_video=false,std::wstring video_label={}) {
    auto f=map_drawer(float(width),float(height),dpi,HudControls{},false,false,false);
    const bool official=part<0;
    HudAction toggle{official?HudActionKind::toggle_official_pin_done:HudActionKind::toggle_item_done,part,index,MarkerFilter::all,official_id};
    auto nav=toggle;nav.kind=official?HudActionKind::nav_official:HudActionKind::jump_item;
    auto out=spot_card_layout(px,py,float(width),float(height),f,has_thumb,toggle,nav,state==1,has_video,std::move(video_label));
    out.buttons[2].enabled=can_nav;
    return out;
}
constexpr bool pin_action(HudActionKind a) {
    return a==HudActionKind::jump_item || a==HudActionKind::toggle_item_done ||
           a==HudActionKind::nav_official || a==HudActionKind::toggle_official_pin_done || a==HudActionKind::inspect_pin || a==HudActionKind::open_video_timestamp;
}
constexpr bool pin_drift_ok(double px,double py,double qx,double qy) {
    const double dx=qx-px,dy=qy-py;return dx*dx+dy*dy<=36.;
}
struct EditLatch {
    bool pinned{},suppressed{};
    void cancel(bool alt) { pinned=false;suppressed=alt; }
    bool update(bool foreground,bool alt,bool esc) {
        if(!foreground || esc) cancel(alt);
        if(!alt) suppressed=false;
        return foreground && !esc && (pinned || (alt && !suppressed));
    }
    void toggle(bool alt) {if(pinned) cancel(alt);else pinned=true;}
};
constexpr bool release_grace(bool inflight,unsigned long long last_held,unsigned long long now) {
    return inflight && now>=last_held && now-last_held<=200;
}
inline ButtonRect board_part(int row,int rows,int part,bool active,bool enabled) {
    float step=std::min(34.f,589.f/std::max(1,rows));
    return {19,111+step*row,364,step,{HudActionKind::select_part,part},L"",active,enabled};
}
inline std::array<ButtonRect,2> board_item(int row,int part,int index,bool active,bool done) {
    float y=130+47.5f*row;
    return {ButtonRect{406,y,576,44,{HudActionKind::jump_item,part,index},L"",active},
            ButtonRect{985,y+4,47,36,{HudActionKind::toggle_item_done,part,index},done?L"☑":L"☐",done}};
}
// page_*.part==0 => column of Ps; -1 => item column, never a part ID.
inline std::vector<ButtonRect> board_footer(const HudControls &c) {
    using A=HudActionKind;
    std::vector<ButtonRect> b{{404,718,98,40,{A::page_prev},L"◀ 上页",false,c.item_prev},
                              {507,718,98,40,{A::page_next},L"下页 ▶",false,c.item_next},
                              {612,718,143,40,{A::mark},L"✓ 标记当前",false,c.can_mark},
                              {761,718,143,40,{A::skip},L"▷ 跳过当前",false,c.can_mark},
                              {910,718,127,40,{A::close_overview},L"✕ 返回"}};
    if(c.part_prev || c.part_next) {
        b.push_back({20,718,153,40,{A::page_prev,0},L"◀ 上页（分P）",false,c.part_prev});
        b.push_back({181,718,158,40,{A::page_next,0},L"下页（分P）▶",false,c.part_next});
    }
    return b;
}
// Same function binds the visible CTA and checks it using fresh native evidence.
// A cleared part always advertises the catalog-order destination, not proximity.
inline HudAction proposal_action(bool cleared,int nearby,int next) {
    const int target=cleared?next:nearby;
    if(target<0) return {};
    return {cleared?HudActionKind::accept_next_part:HudActionKind::accept_proposal,target};
}

struct RenderedRoutePin {
    float x{},y{};int part{-1},index{-1};
    std::string_view official_id{};Kind kind{};int state{};
    float ink_radius{},opaque_radius{};
    bool operator==(const RenderedRoutePin&) const=default;
};
// Culling is done after all paint/label passes, before constructing the input
// region. A fully covered glyph must not still catch clicks via its 14px halo.
template<class Mask>
inline void drop_covered_pins(std::vector<RenderedRoutePin> &pins,const Mask &panels) {
    std::size_t out=0;
    for(std::size_t i=0;i<pins.size();++i) {
        const auto &p=pins[i];
        bool hidden=std::any_of(panels.begin(),panels.end(),[&](const auto &r) {
            return p.x>=r.left && p.x<r.right && p.y>=r.top && p.y<r.bottom;
        });
        for(std::size_t j=i+1;!hidden && j<pins.size();++j) {
            const auto &top=pins[j];
            const float free=top.opaque_radius-p.ink_radius;
            if(p.ink_radius<=0 || free<0) continue;
            const float dx=p.x-top.x,dy=p.y-top.y;
            hidden=dx*dx+dy*dy<=free*free;
        }
        if(!hidden) pins[out++]=p;
    }
    pins.resize(out);
}

inline HudAction hit_route_pin(std::span<const RenderedRoutePin> pins,float x,float y,bool right,double radius=14.) {
    // Only points painted at their own anchors enter this list. Distances are
    // physical client pixels. Give a co-located route glyph (centers <=6px
    // apart) slight priority over the nearest official; never extend the hit radius.
    const RenderedRoutePin *route=nullptr,*official=nullptr;
    double rd=radius*radius,od=rd;
    for(const auto &p:pins) {
        const double dx=double(p.x)-x,dy=double(p.y)-y,d=dx*dx+dy*dy;
        if(p.part>=0 && p.index>=0 && d<=rd) {route=&p;rd=d;}
        else if(p.part==-1 && p.index==-1 && !p.official_id.empty() && d<=od) {official=&p;od=d;}
    }
    if(official && od<rd) {
        route=nullptr;rd=radius*radius;
        for(const auto &p:pins) {
            if(p.part<0 || p.index<0) continue;
            const double sx=double(p.x)-official->x,sy=double(p.y)-official->y;
            const double dx=double(p.x)-x,dy=double(p.y)-y,d=dx*dx+dy*dy;
            if(sx*sx+sy*sy<=36. && d<=rd) {route=&p;rd=d;}
        }
    }
    if(route)
        return {right?HudActionKind::jump_item:HudActionKind::toggle_item_done,route->part,route->index};
    if(official) return {right?HudActionKind::nav_official:HudActionKind::toggle_official_pin_done,-1,-1,MarkerFilter::all,official->official_id};
    return {};
}
} // namespace tg
