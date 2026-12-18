#pragma once
#include "app/series_navigation.hpp"
#include "theme.hpp"

namespace tg::hud {
constexpr std::array<std::uint32_t,kind_names.size()> swatches{
    0xcad2db,0xffce61,0x7eebff,0xf8f6e8,0xd7a1ff,0xff9385,0x83b3ff,0xf5a237,0x88edbb,0xcad2db
};
constexpr std::uint32_t tone(Kind kind) {
    auto i=std::size_t(kind);return swatches[i<swatches.size()?i:0];
}
// Design coordinates stay in DIPs. The child window and its D2D target
// are sized in physical client pixels, clamped after rounding. Keep clear
// of the compass when the right gutter is too narrow at high DPI.
struct CardBox {int x,y,w,h;};
inline CardBox card_box(int width,int height,float dpi,int compass_width,int compass_bottom) {
    if(width<=0 || height<=0) return {};
    dpi=std::clamp(dpi,.85f,2.875f);
    int inset=std::min({int(28*dpi),width/16,height/16});
    int gap=std::min({int(8*dpi),width/32,height/32});
    float scale=std::min({dpi,(width-2*inset)/348.f,(height-2*gap)/284.f});
    int top=int(115*dpi);
    if(width-inset-std::max(1,int(348*scale))<(width+compass_width)/2+gap) {
        int below=std::clamp(compass_bottom+gap,0,height-1);
        scale=std::min(scale,std::max(1,height-below-gap)/284.f);
        top=below;
    }
    int w=std::clamp(int(348*scale),1,width);
    int h=std::clamp(int(284*scale),1,height);
    return {std::clamp(width-w-inset,0,width-w),std::clamp(top,0,height-h),w,h};
}
// R7 draws two independently invalidated surfaces. The top inset is
// intentionally in client pixels; the row and side stack are logical DIPs.
// Keep the old card_box() above for the historical R6 bounds fixture only.
inline constexpr int strip_width=704,strip_height=46,stack_width=268,stack_height=426;
inline CardBox strip_box(int width,int height,float dpi,Rect map) {
    if(width<=0 || height<=0) return {};
    dpi=std::clamp(dpi,.85f,2.875f);
    // The measured 16:10 client reserves the first 46 physical px for game UI.
    const bool tall=height>=1200 && double(width)/height<=1.65;
    int top=std::min(tall?46:8,height-1);
    int safe=width-std::min(24,width/8);
    // With the stock top-left minimap, keep the *centered* bar off it.
    if(map.w && map.y<top+int(strip_height*dpi) && map.x+map.w<width/2-16)
        safe=std::min(safe,width-2*(map.x+map.w+8));
    float scale=std::min({dpi,float(safe)/strip_width,float(height-top)/strip_height});
    int w=std::clamp(int(strip_width*scale),1,width);
    int h=std::clamp(int(strip_height*scale),1,height-top);
    return {(width-w)/2,top,w,h};
}
constexpr int stack_desired(bool edit,bool held) {return edit?690:held?458:stack_height;}
inline float stack_transform(int w,int h,int desired) {
    return std::min(w/float(stack_width),h/float(desired));
}
inline CardBox stack_box(int width,int height,float dpi,Rect map,CardBox strip,int desired=stack_height) {
    if(width<=0 || height<=0) return {};
    dpi=std::clamp(dpi,.85f,2.875f);
    int gap=std::min(8,height/16);
    int above=std::min(height-1,strip.y+strip.h+gap),below=height-gap;
    // A user-calibrated map may be lower than usual. Use whichever free
    // vertical interval is larger, rather than covering their minimap.
    if(map.w && map.x<int((stack_width+20)*dpi) && map.y+map.h>above) {
        int free_top=map.y-gap-above,free_bottom=below-map.y-map.h-gap;
        if(free_top>free_bottom && free_top>0) below=map.y-gap;
        else if(free_bottom>0) above=map.y+map.h+gap;
    }
    // At high DPI, clamp the stack uniformly at its desired height rather
    // than letting its top drift up into the minimap.
    if(below==height-gap && desired==stack_height) above=std::max(above,int(.36f*height));
    int space=std::max(1,below-above);
    float scale=std::min({dpi,width*.33f/stack_width,float(space)/desired});
    int w=std::clamp(int(stack_width*scale),1,width);
    int h=std::clamp(int(desired*scale),1,space);
    return {std::clamp(int(20*scale),0,width-w),
            std::clamp(int(.36f*height),above,std::max(above,below-h)),w,h};
}
inline std::wstring short_title(std::wstring s) {
    auto sep=s.find_first_of(L" 　【");
    if(sep!=std::wstring::npos && sep>0) s.resize(sep);
    return compact(std::move(s),7);
}
// Wrap only at category boundaries. The maximum is nine nonempty kinds;
// counts include skipped items, exactly as in the pending list.
struct CategoryRows {
    std::array<std::wstring,5> lines{};
    int count{};
    explicit CategoryRows(const Navigation &nav) {
        int width=0;
        for(std::size_t i=1;i<kind_names.size();++i) if(nav.counts()[i]) {
            auto name=kind_titles[i];
            auto amount=std::to_wstring(nav.counts()[i]);
            int cost=int(13*name.size()+8*amount.size()+6);
            if(!count || width+22+cost>242) {++count;width=0;}
            auto &row=lines.at(count-1);
            if(width) {row+=L"  ·  ";width+=22;}
            row+=name;row+=L" ";row+=amount;width+=cost;
        }
    }
    CategoryRows()=default;
};
enum class Stage { cleared,active,new_part,unavailable };
inline Stage stage(const Navigation *nav) {
    if(!nav || !(nav->remaining()+nav->completed())) return Stage::unavailable;
    if(nav->cleared()) return Stage::cleared;
    return nav->completed() || nav->skipped()?Stage::active:Stage::new_part;
}
// Keep unavailable pages separate from completed ones, even if both have zero
// remaining. Stable group order and explicit indices survive a sparse P list.
struct Board {
    std::array<int,256> order{};
    std::array<int,4> totals{};
    int start{};
    explicit Board(const SeriesNavigation &s) {
        int next=0;
        for(Stage g:{Stage::cleared,Stage::active,Stage::new_part,Stage::unavailable}) {
            for(int i=0;i<int(s.series().parts.size());++i) {
                if(stage(s.at(i))!=g) continue;
                if(i==s.current()) start=(next/31)*31;
                order.at(next++)=i;++totals[std::size_t(g)];
            }
        }
    }
};
struct Chevrons {
    struct Arrow {XY tip,first,second;};
    std::array<Arrow,8> values{};
    int count{},last_edge{-1};
    double offset{19.};
    void add(int edge,XY a,XY b,double radius) {
        if(count==int(values.size())) return;
        if(last_edge+1!=edge) offset=19.;
        last_edge=edge;
        double dx=b.x-a.x,dy=b.y-a.y,len=std::hypot(dx,dy);
        if(len<.01) return;
        dx/=len;dy/=len;
        for(;offset<len && count<int(values.size());offset+=44.) {
            XY p{a.x+offset*dx,a.y+offset*dy};
            auto dist=std::hypot(p.x,p.y);
            if(dist<14 || dist+9>radius) continue;
            values[count++]={p,{p.x-6*dx-4*dy,p.y-6*dy+4*dx},
                               {p.x-6*dx+4*dy,p.y-6*dy-4*dx}};
        }
        offset-=len;
    }
};
} // namespace tg::hud
