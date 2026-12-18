#pragma once
#include <chrono>
namespace tg::cadence {
inline constexpr std::chrono::milliseconds capture(bool blocked,bool active_world,bool sleeping,bool active_minimap=false) {
    using namespace std::chrono_literals;
    return blocked?1000ms:active_world?40ms:sleeping?220ms:active_minimap?65ms:85ms;
}
inline constexpr double warm_seconds=.036,cold_seconds=.450;
inline constexpr bool probe(bool indexed,bool minimap,bool warm,double now,double last,double mini_lost=-1) {
    return indexed && !minimap && (last<0 || now>=last+(warm?warm_seconds:mini_lost>=0 && now>=mini_lost && now-mini_lost<=1.8?.150:cold_seconds));
}
}
