#pragma once
#include "app/navigation.hpp"
#include <cwchar>

namespace tg {
namespace paint {
inline constexpr std::uint32_t red=0xe8453c,gold=0xffd166,ink=0x151316;
inline constexpr std::uint32_t neutral=0x75f4dc,muted=0x9c9795;
}
enum class Cue {none,marked,skipped,undo,pass,official_marked,official_restored,official_undo,auto_marked};
struct Feedback {
    Cue cue{Cue::none};
    int ordinal{};
    bool teleport{};
    bool operator==(const Feedback &) const=default;
};
enum class UshiMood {happy,celebrate,dozy,teleport};
inline UshiMood ushi_mood(Feedback feedback,bool sleeping,bool cleared) {
    if(cleared || feedback.cue==Cue::marked || feedback.cue==Cue::auto_marked) return UshiMood::celebrate;
    if(feedback.teleport) return UshiMood::teleport;
    if(sleeping) return UshiMood::dozy;
    return UshiMood::happy;
}
inline std::array<wchar_t,120> cue_text(Theme theme,Feedback event) {
    std::array<wchar_t,120> text{};
    const wchar_t *format=L"";
    switch(event.cue) {
    case Cue::auto_marked: format=L"✓ 自动识别已收集 #%d · 4 秒内按 Alt+Z 撤销";break;
    case Cue::marked: format=theme==Theme::itto?
        L"哈哈！本大爷收下 #%d 了！[Alt+Z 撤销]":L"已标记 #%d   [Alt+Z 撤销]";break;
    case Cue::skipped: format=L"已跳过 #%d   [Alt+Z 撤销]";break;
    case Cue::undo: format=L"已撤销，回到 #%d";break;
    case Cue::pass: format=L"路过未标？按 F9 标记";break;
    case Cue::official_marked: format=L"官方点已收集 · 4 秒内 Alt+Z 撤销";break;
    case Cue::official_restored: format=L"官方点已恢复为未收集 · 4 秒内 Alt+Z 撤销";break;
    case Cue::official_undo: format=L"已撤销官方点标记变更";break;
    case Cue::none: break;
    }
    std::swprintf(text.data(),text.size(),format,event.ordinal);
    return text;
}
inline std::wstring compact(std::wstring text,std::size_t limit) {
    for(auto &c:text) if(c<32) c=L' ';
    if(text.size()<=limit) return text;
    if(limit && text[limit-1]>=0xd800 && text[limit-1]<=0xdbff) --limit;
    text.resize(limit);return text+L"…";
}
inline std::wstring part_label(int n) {
    return (n<10?L"P0":L"P")+std::to_wstring(n);
}
inline std::wstring ready_message(int number) {
    return L"荒泷派宝箱助手已就位！切回《原神》窗口，"+part_label(number)+L" 路线马上出现～";
}
inline const wchar_t *finish_message(Theme theme,bool next) {
    if(theme==Theme::itto) return next?
        L"★ 哈哈！本 P 全清完啦！按 F7 进下一未清分集！":
        L"★ 哈哈！本 P 全清完啦！当前可用分集都收齐啦！";
    return next?L"本集已完成 · 按 F7 进入下一未清分集":L"所有可用分集已完成 · F8 查看手账";
}
inline std::wstring part_status(const Navigation *nav,bool metadata) {
    if(!nav) return metadata?L"待学习":L"文件不可用";
    int total=nav->completed()+nav->remaining();
    if(!total) return L"无收集点";
    if(nav->cleared()) return L"✓ 已清";
    if(!nav->completed() && !nav->skipped()) return L"○ 0/"+std::to_wstring(total);
    return L"◆ 剩 "+std::to_wstring(nav->remaining())+L" 个";
}
inline int completion_rate(const Navigation &nav) {
    int total=nav.completed()+nav.remaining();
    return total?100*nav.completed()/total:-1;
}
inline std::wstring category_label(const Navigation &nav,std::size_t i) {
    if(!i || i>=kind_names.size()) return {};
    int skipped=nav.skipped_counts()[i];
    return std::wstring(kind_titles[i])+L"  "+std::to_wstring(nav.counts()[i]-skipped)+
           L" / "+std::to_wstring(skipped);
}
inline std::wstring count_label(const Navigation &nav) {
    return L"剩 "+std::to_wstring(nav.remaining())+L" 个  ("+std::to_wstring(nav.completed())+
           L"/"+std::to_wstring(nav.completed()+nav.remaining())+L")";
}
inline std::wstring realm_label(const Waypoint &p) {
    if(p.realm!=Realm::shadow_realm) return {};
    return p.realm_index?L" · 影域 "+std::to_wstring(p.realm_index):L" · 影域";
}
inline std::wstring toast(Theme theme,Feedback event,int part,int left) {
    auto line=std::wstring(cue_text(theme,event).data());
    if(part<=0 || (event.cue!=Cue::marked && event.cue!=Cue::skipped)) return line;
    std::wstring action;
    if(event.cue==Cue::skipped) action=L"已跳过 #";
    else action=theme==Theme::itto?L"本大爷收下 #":L"已标记 #";
    return part_label(part)+L"  "+action+std::to_wstring(event.ordinal)+
           (event.cue==Cue::marked?L"  −1  ·  ":L"  ·  ")+L"剩 "+std::to_wstring(left)+L" 个  [Alt+Z 撤销]";
}
inline const wchar_t *transition_text(Theme theme) {
    return theme==Theme::itto?L"换个地方寻宝！请传送到下一段起点":L"请传送至下一段起点";
}
inline const wchar_t *idle_text(Theme theme) {
    return theme==Theme::itto?L"阿丑等你回到地图":L"等待小地图";
}
inline const wchar_t *complete_text(Theme theme) {
    return theme==Theme::itto?L"这集收齐啦！":L"本集已完成";
}
// Original geometric emblem in premultiplied 32-bit BGRA, supersampled 4x.
// No icon files, system stock icons or copied game imagery.
inline std::array<std::uint32_t,32*32> tray_pixels(Theme theme) {
    std::array<std::uint32_t,32*32> out{};
    auto sample=[&](double x,double y)->std::uint32_t {
        using namespace paint;
        double r=x*x+y*y,u=std::abs(x);
        if(theme==Theme::minimal) {
            if(r>210) return 0;
            if(y>=-10 && y<=8 && u<=(y+10)*.42 && y<3+u*.68) return neutral;
            return ink;
        }
        if(y>=-15 && y< -3 && u>=5-.5*(y+3) && u<=13.5-.024*(y+11)*(y+11))
            return gold;
        if(r>186) return 0;
        if(r>130) return red;
        if(std::abs(y+1.7+.43*(u-5))<=1.25 && u>2 && u<8.8) return gold;
        if(x*x/49+(y-5)*(y-5)/10<=1) return ((u-2.7)*(u-2.7)+(y-5)*(y-5)<1.7)?ink:red;
        return ink;
    };
    for(int y=0;y<32;++y) for(int x=0;x<32;++x) {
        unsigned a=0,r=0,g=0,b=0;
        for(int j=0;j<4;++j) for(int i=0;i<4;++i) {
            auto c=sample(x-16+(i+.5)*.25,y-16+(j+.5)*.25);
            if(c) {a+=255;r+=c>>16;g+=(c>>8)&255;b+=c&255;}
        }
        out[32*y+x]=(a/16<<24)|(r/16<<16)|(g/16<<8)|(b/16);
    }
    return out;
}
} // namespace tg
