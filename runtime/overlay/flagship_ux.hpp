#pragma once
#include "storage/route.hpp"
#include <cmath>
#include <span>
#include <string_view>
namespace tg::hud {
// Strings in a route are data, never executable URLs. Only ASCII BV letters
// and digits and bounded, freshly formatted decimal values enter this URL.
inline constexpr std::string_view bilibili_prefix="https://www.bilibili.com/video/BV";
inline std::wstring format_mmss(double seconds) {
    if(!std::isfinite(seconds) || seconds<0 || seconds>86400)return {};
    const int t=static_cast<int>(seconds);
    const auto two=[](int n){return (n<10?L"0":L"")+std::to_wstring(n);};
    return (t>=3600?std::to_wstring(t/3600)+L":"+two(t/60%60):two(t/60))+L":"+two(t%60);
}
inline std::string bilibili_timestamp_url(std::string_view bv,int part,double seconds) {
    if(!valid_bvid(bv) || bv=="BV1xx0000000" || part<1 || part>256 ||
       !std::isfinite(seconds) || seconds<0 || seconds>86400)return {};
    return std::string(bilibili_prefix)+std::string(bv.substr(2))+"?p="+
        std::to_string(part)+"&t="+std::to_string(static_cast<int>(seconds));
}
inline std::wstring clean_part_title(std::wstring_view raw) {
    auto punctuation=[](wchar_t c){return c<=32 || std::wstring_view(L"　·|｜/，,。.:：;；、【】（）()—–-").find(c)!=std::wstring_view::npos;};
    auto space=[](wchar_t c){return c<=32 || c==L'　';};
    while(!raw.empty() && space(raw.front()))raw.remove_prefix(1);
    size_t end=raw.size();
    for(size_t i=0;i<end;++i){
        const auto rest=raw.substr(i);
        if(rest.starts_with(L"（") || rest.starts_with(L"【") || rest.starts_with(L"|") || rest.starts_with(L"｜") ||
           (rest.starts_with(L"(") && i+1<end && raw[i+1]>=L'0' && raw[i+1]<=L'9') ||
           (i && space(raw[i-1]) && (rest.starts_with(L"共") || rest.starts_with(L"成就数") ||
             (raw[i]==L'-' && i+1<end && space(raw[i+1]))))){end=i;break;}
    }
    while(end && punctuation(raw[end-1]))--end;
    // Ten Unicode scalar values, without splitting UTF-16 surrogate pairs.
    size_t n=0;for(int chars=0;n<end && chars<10;++chars,++n)
        if(raw[n]>=0xd800 && raw[n]<=0xdbff && n+1<end && raw[n+1]>=0xdc00 && raw[n+1]<=0xdfff)++n;
    while(n && punctuation(raw[n-1]))--n;
    return std::wstring(raw.substr(0,n));
}
inline int sublayer_tag(const Waypoint &p) {return p.realm==Realm::shadow_realm?2:p.layer!=0?1:0;}
struct CornerStamp {
    float dx{},dy{},r{};
    float damage_radius() const {return std::hypot(dx,dy)+r+1.5f;}
};
inline CornerStamp corner_stamp(float r,bool right,int digits=1){
    const float stamp=right?7.4f:std::max(7.2f,2.95f*digits+2.8f);
    return {(right?1.f:-1.f)*(r*.76f+2.f),-r*.77f-2.f,stamp};
}
struct MiniAnchor {double x,y;};
inline bool minimap_pin_spacing_ok(double x,double y,std::span<const MiniAnchor> placed,double min_dist) {
    if(!(min_dist>=0) || !std::isfinite(min_dist) || !std::isfinite(x) || !std::isfinite(y))return false;
    for(auto q:placed){double dx=q.x-x,dy=q.y-y;if(dx*dx+dy*dy<min_dist*min_dist)return false;}
    return true;
}
// Adjacency in the pending catalog sequence, not a navigation path. Never
// join the two sides of an excursion into another layer / realm / realm index.
template<class Emit> inline void part_chain(std::span<const Point> pts,std::span<const int> pending,
                                            const Waypoint &space,Emit emit) {
    int prev=-1;
    for(int i:pending){
        if(i<0 || size_t(i)>=pts.size() || !space.same_space(pts[i])){prev=-1;continue;}
        if(prev>=0)emit(prev,i);
        prev=i;
    }
}
}
