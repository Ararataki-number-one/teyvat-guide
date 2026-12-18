#pragma once

namespace tg {
// UI states are deliberately less specific than game scenes: a dark/flat
// ROI is evidence about the pixels, not proof of a menu, loading screen,
// region boundary or broken GPU. No coordinates or images are surfaced.
enum class GuideHealth {
    away, paused, demo, calibrating, overview, layout_invalid, overlay_recovering,
    awaiting_frame, frame_waiting, frame_recovering, frame_denied, frame_failed, elevated_fallback, world_pending,
    low_detail, checking, unconfirmed, minimap, world
};
struct GuideContext {
    bool foreground{}, visible{true}, demo{}, calibrating{}, overview{};
    bool layout_invalid{}, overlay_recovering{}, mini_ok{}, world_ok{};
};

constexpr GuideHealth guide_health(GuideHealth observed,GuideContext c) noexcept {
    if(!c.visible) return GuideHealth::paused;
    if(!c.foreground) return GuideHealth::away;
    if(c.overlay_recovering) return GuideHealth::overlay_recovering;
    if(c.layout_invalid) return GuideHealth::layout_invalid;
    if(c.calibrating) return GuideHealth::calibrating;
    if(c.overview) return GuideHealth::overview;
    if(c.demo) return GuideHealth::demo;
    // Present a lock only for the exact snapshot eligible to be rendered,
    // not a newer or older observation from the capture thread.
    if(c.world_ok && observed==GuideHealth::world) return GuideHealth::world;
    if(c.mini_ok && observed==GuideHealth::minimap) return GuideHealth::minimap;
    if(observed==GuideHealth::world || observed==GuideHealth::minimap ||
       observed==GuideHealth::away || observed==GuideHealth::paused) return GuideHealth::checking;
    return observed;
}

struct GuideWords {
    const wchar_t *title,*compact,*tip,*hint;
};

constexpr GuideWords guide_words(GuideHealth h) noexcept {
    switch(h) {
    case GuideHealth::away: return {L"等待游戏前台",L"等游戏…",L"切回游戏即可定位",L"先切回原神，助手不会操作游戏。"};
    case GuideHealth::paused: return {L"助手已暂停",L"暂停",L"按 F11 恢复引导",L"回到游戏后按 F11 恢复。"};
    case GuideHealth::demo: return {L"离线演示",L"演示",L"离线演示 · F8 手账",L"演示进度与正式进度分开。"};
    case GuideHealth::calibrating: return {L"正在预览采集框",L"采集框",L"正在预览采集框（不定位）",L"框消失后会自动继续定位。"};
    case GuideHealth::overview: return {L"正在查看手账",L"看手账",L"正在查看手账 · F8 返回",L"关闭手账后会继续定位。"};
    case GuideHealth::layout_invalid: return {L"采集框超出窗口",L"采集框",L"采集框超出窗口，可预览采集框",L"从托盘选择「显示 5 秒采集框」核对位置。"};
    case GuideHealth::overlay_recovering: return {L"正在恢复引导显示",L"恢复中…",L"正在恢复引导显示",L"如果反复出现，可试原神的无边框窗口模式。"};
    case GuideHealth::awaiting_frame: return {L"等到第一帧才定位",L"等画面…",L"已找到原神，正在等待画面",L"让游戏留在前台即可。"};
    case GuideHealth::frame_waiting: return {L"画面暂未更新",L"等画面…",L"没有收到新游戏画面",L"保持游戏在前台；若一直不更新，可试无边框窗口。"};
    case GuideHealth::frame_recovering: return {L"正在重新接收画面",L"重连中…",L"正在重新接收游戏画面",L"重新对齐前不显示旧路线。"};
    case GuideHealth::frame_denied: return {L"系统拒绝采集",L"采集被拒",L"系统拒绝读取原神画面",L"若窗口受保护，助手不会尝试读取。否则可先核对采集权限和无边框设置。"};
    case GuideHealth::frame_failed: return {L"暂时读不到游戏画面",L"采集失败",L"暂时读不到原神画面",L"可试原神的无边框窗口模式。"};
    case GuideHealth::elevated_fallback: return {L"已切换采集方式",L"备用采集",L"权限不同 · 使用备用采集",L"若仍无法定位，试无边框或在启动页手动选择相同权限。"};
    case GuideHealth::world_pending: return {L"正在对齐大地图",L"对齐中…",L"正在对齐大地图 · 暂停显示旧点位",L"正在核对当前视野，不沿用旧位置。"};
    case GuideHealth::low_detail: return {L"有画面，但地图细节太少",L"细节太少",L"已读到画面，地图细节太少",L"回到小地图清楚的游戏画面后再试。"};
    case GuideHealth::checking: return {L"正在辨认地图",L"辨认中…",L"已读到画面，正在辨认地图",L"保持地图可见，我在核对位置。"};
    case GuideHealth::unconfirmed: return {L"还没找到可确认的地图位置",L"尚未对齐",L"有画面，但还没对齐地图",L"确认在已载入的区域，也可打开大地图再试。"};
    case GuideHealth::minimap: return {L"小地图已定位",L"已定位",L"小地图已定位 · F8 手账",L"小地图已经对齐当前路线地图。"};
    case GuideHealth::world: return {L"大地图已对齐",L"已对齐",L"大地图已对齐 · 可照常拖动、缩放或点锚点",L"查看时可照常点原神的锚点。"};
    }
    return guide_words(GuideHealth::checking);
}
} // namespace tg
