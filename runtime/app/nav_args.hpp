#pragma once
#include "navigator.hpp"
#include <stdexcept>
namespace tg {
inline NavigationMode nav_arg(std::wstring_view s) {
    if(s==L"auto" || s==L"up_graph") return NavigationMode::up_graph;
    if(s==L"gps" || s==L"terrain_guess") return NavigationMode::terrain_guess;
    if(s==L"video") return NavigationMode::video;
    throw std::invalid_argument("navigation mode expects up_graph, video or terrain_guess");
}
}
