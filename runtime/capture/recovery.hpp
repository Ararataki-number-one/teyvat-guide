#pragma once
namespace tg {
enum class Backend { automatic, wgc, dxgi, gdi };
enum class CaptureResult { fresh, waiting, failed, denied, recovering };
enum class CaptureHealth { ok, elevated_fallback, denied, failed };
enum class CapturePhase {none, affinity, geometry, elevation, wgc_start, wgc_frame,
                         dxgi_start, dxgi_frame, gdi_frame, masked};
struct CaptureDiagnostic {
    CaptureHealth health{CaptureHealth::ok};
    CapturePhase phase{CapturePhase::none};
    long code{}; // original HRESULT, or HRESULT_FROM_WIN32(GetLastError())
};
// Pure Win32 style/policy checks; an unreadable or protected affinity never passes.
constexpr bool is_clickthrough_hud_overlay(unsigned long styles) noexcept {
    return (styles & 0x80020UL)==0x80020UL; // WS_EX_LAYERED and WS_EX_TRANSPARENT
}
inline constexpr wchar_t passive_composition_class[]=L"TeyvatGuide.PassiveComposition.R20";
// This additional path is only for our own disabled, transparent DComp HWND.
// There is no exception for unknown affinity, other owners or an active HWND.
constexpr bool safe_overlap(bool own,bool affinity_known,unsigned long affinity,unsigned long styles,
                            bool matching_class=false,unsigned long window_style=0) noexcept {
    constexpr unsigned long ex=0x00200000UL|0x08000000UL|0x20UL|0x80UL|0x8UL;
    constexpr unsigned long ws=0x80000000UL|0x08000000UL; // POPUP | DISABLED
    if(own && (matching_class || (styles&0x00200000UL)))
        return matching_class && (styles&ex)==ex && !(styles&0x80000UL) &&
               (window_style&ws)==ws && affinity_known && affinity==0x11;
    return affinity_known && (own ? affinity==0x11 && (styles&0x80000UL)
                                   : affinity==0 && is_clickthrough_hud_overlay(styles));
}
constexpr bool hard_latch(CapturePhase phase) noexcept {
    return phase==CapturePhase::masked || phase==CapturePhase::affinity;
}
constexpr Backend initial_backend(Backend preferred) noexcept {
    return preferred==Backend::automatic ? Backend::wgc : preferred;
}
constexpr bool wait_without_rebuild(bool delivered,int misses) noexcept {
    return delivered || misses<=40;
}
// A candidate full-window rectangle must account for the *actual texture* and
// contain the entire client. Matching only its nominal size is insufficient.
constexpr bool valid_capture_origin(int tw,int th,int bw,int bh,int x,int y,int cw,int ch) {
    return bw>0 && bh>0 && tw-bw>=-2 && tw-bw<=2 && th-bh>=-2 && th-bh<=2 &&
           cw>0 && ch>0 && cw<=tw && ch<=th &&
           x>=0 && y>=0 && x<=tw-cw && y<=th-ch;
}
struct RecoveryPlan {CaptureResult result;Backend retry;};
// DXGI's mask bit is desktop-output wide and does not identify the
// protected surface. An unprotected game HWND is not proof that the bit
// came from our own overlays. No alternate backend after this signal.
constexpr RecoveryPlan desktop_failure_policy(Backend preferred, bool eligible_desktop,
                                              bool target_confirmed_open, bool masked,
                                              bool capability_unavailable) noexcept {
    if(!target_confirmed_open || masked)
        return {CaptureResult::denied,Backend::automatic};
    if(preferred==Backend::automatic && eligible_desktop && capability_unavailable)
        return {CaptureResult::recovering,Backend::gdi};
    return {CaptureResult::failed,Backend::automatic};
}
constexpr bool elevated_fallback_allowed(bool affinity_confirmed_none,bool elevation_mismatch,
                                         bool wgc_privilege_error,bool foreground_unobscured) noexcept {
    return affinity_confirmed_none && elevation_mismatch && wgc_privilege_error && foreground_unobscured;
}
// No alternate source is authorized by a lost device, a generic WGC error,
// or a denied DXGI/GDI operation. Same-backend rebuild remains bounded.
inline RecoveryPlan recovery(Backend,Backend current,bool denied,bool lost,int consecutive_losses) {
    if(denied) return {CaptureResult::denied,Backend::automatic};
    if(lost && consecutive_losses==1) return {CaptureResult::recovering,current};
    return {CaptureResult::failed,Backend::automatic};
}
}
