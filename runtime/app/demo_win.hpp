#pragma once
#include "series_navigation.hpp"
#include <windows.h>
#include <filesystem>
#include <array>
namespace tg {
// A normal, self-owned top-level HWND. The companion must acquire and
// track its actual pixels; there is no position injection into Pipeline.
class DemoWindow {
    HWND win_{};
    HBITMAP images_[2]{};
    std::array<POINT,2> starts_{{{199,180},{444,271}}};
    int cx_{199},cy_{180},layer_{},part_{},pending_{},focus_{},index_{};
    static LRESULT CALLBACK dispatch(HWND,UINT,WPARAM,LPARAM);
    void repaint(HDC);
    void jump(int layer);
public:
    ~DemoWindow();
    HWND start(const std::filesystem::path&,const SeriesNavigation&);
    void focus(const SeriesNavigation&);
    static constexpr Rect region{34,228,240,240};
};
}
