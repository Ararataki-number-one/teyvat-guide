#pragma once
#include "capture/world_frame.hpp"
#include <cstdint>
namespace tg {
// Pixel disks in the input proxy belong only to a measured, stationary view.
// The independently drawn drawer does not use this predicate.
inline constexpr bool world_pins_interactive(bool valid,bool pass,bool held,bool drag,bool moving_recently) noexcept {
    return valid && !pass && !held && !drag && !moving_recently;
}
inline constexpr bool world_pins_interactive(bool proven,bool pass,bool held,bool drag,
                                   std::uint64_t now,std::uint64_t suppressed_until) noexcept {
    return world_pins_interactive(proven,pass,held,drag,now<suppressed_until);
}
struct WorldPinMotion {
    WorldView measured_anchor{},display_anchor{};
    std::uint64_t until{};
    static bool same_space(const WorldView &a,const WorldView &b) {
        return a.valid() && b.valid() && a.width==b.width && a.height==b.height &&
            a.layer==b.layer && a.epoch==b.epoch;
    }
    static bool moved(const WorldView &a,const WorldView &b) {
        return !same_space(a,b) || std::hypot(a.x-b.x,a.y-b.y)>1.5*b.scale ||
            std::abs(a.scale/b.scale-1.)>.005;
    }
    void observe(const WorldView &measured,const WorldView &display,std::uint64_t now) {
        if(!same_space(measured,display)){*this={};return;}
        // Keep a fixed anchor for sub-threshold steps; many tiny deltas still
        // count as motion. Identical frames must not refresh the timeout.
        if(moved(measured,measured_anchor) || moved(display,display_anchor)) {
            until=now+85;measured_anchor=measured;display_anchor=display;
        }
    }
};
} // namespace tg
