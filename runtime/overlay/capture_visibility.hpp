#pragma once
#include "capture/recovery.hpp"

namespace tg {
// Preference-level rule: automatic is eligible in principle. Never pass an
// unresolved live backend to this helper alone to authorize WDA_NONE.
constexpr bool should_exclude_from_capture(Backend backend,bool allow_capture) noexcept {
    return !allow_capture || (backend!=Backend::wgc && backend!=Backend::automatic);
}
// Capture::backend() may identify an attempted source. Require a frame accepted
// by the active generation AND a WGC frame-stage success (including subsequent
// "no new frame" waits); startup, idle/paused, masked and retries fail closed.
constexpr bool exclude_live_visual(Backend requested,Backend observed,Backend reported,double accepted_frame_age,
                                   CaptureDiagnostic d,bool allow_capture) noexcept {
    return should_exclude_from_capture(requested,allow_capture) ||
           observed!=Backend::wgc || reported!=Backend::wgc || !(accepted_frame_age>=0) ||
           d.health!=CaptureHealth::ok || d.phase!=CapturePhase::wgc_frame || (d.code!=0 && d.code!=1);
}
}
