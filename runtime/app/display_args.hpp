#pragma once
#include <algorithm>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
namespace tg {
// Only the tray writes saved; a CLI opt-in must not leak into unrelated saves.
struct CapturePreference {
    bool saved{},session{};
    bool enabled() const {return saved || session;}
    bool consume(std::wstring_view arg) {
        if(arg!=L"--allow-capture") return false;
        if(session) throw std::invalid_argument("duplicate --allow-capture");
        session=true;return true;
    }
    void toggle() {bool next=!enabled();session=false;saved=next;}
};
struct DisplayArgs {std::optional<int> opacity,scale;std::optional<bool> hide,chain,capture;};
inline DisplayArgs display_args(std::span<const std::wstring_view> args) {
    DisplayArgs d;
    if(args.empty() || args.size()>10 || args.size()%2) throw std::invalid_argument("invalid display switches");
    for(size_t i=0;i<args.size();i+=2) {
        auto k=args[i],v=args[i+1];
        if(k==L"--auto-hide-menus" && !d.hide && (v==L"on" || v==L"off")) {d.hide=v==L"on";continue;}
        if(k==L"--show-part-chain" || k==L"--capture-visible") {
            auto &dest=k==L"--show-part-chain"?d.chain:d.capture;
            if(dest || (v!=L"on" && v!=L"off"))throw std::invalid_argument("invalid display toggle");
            dest=v==L"on";continue;
        }
        bool opacity=k==L"--overlay-opacity";
        if((!opacity && k!=L"--hud-scale") || v.empty() || v.size()>3 || v[0]==L'0') throw std::invalid_argument("invalid display option");
        int n=0;for(auto c:v){if(c<L'0' || c>L'9') throw std::invalid_argument("expected integer");n=n*10+int(c-L'0');}
        auto &dest=opacity?d.opacity:d.scale;
        if(dest || (opacity?(n<60 || n>100):(n<85 || n>115))) throw std::invalid_argument("invalid display value");
        dest=n;
    }
    return d;
}
inline int next_opacity(int n){return n<65?65:n<80?80:n<95?95:n<100?100:65;}
inline int effective_opacity(int n,bool edit){return edit?std::max(92,n):n;}
inline bool context_hidden(bool enabled,double lost_for,bool edit,bool pinned,bool board,bool calibration,bool problem){
    return enabled && lost_for>2.8 && !edit && !pinned && !board && !calibration && !problem;
}
}
