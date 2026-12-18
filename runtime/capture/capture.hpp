#pragma once
#include "frame.hpp"
#include "recovery.hpp"
#include <windows.h>
#include <memory>

namespace tg {
struct ElevationPair {int self{-1},game{-1};};
ElevationPair capture_elevation(HWND foreground);
class Capture {
    class Impl;
    std::unique_ptr<Impl> impl_;
public:
    Capture();
    ~Capture();
    CaptureResult grab(HWND game,const Layout &regions,CaptureFrame &frame,Backend preferred,bool include_aux,bool probe_big=false);
    // On this grab only: timestamp of the last same-content WGC frame.
    // -1 for initial/ordinary waits, DXGI timeout, failure, or real pixels.
    double unchanged_wgc_source() const;
    Backend backend() const;
    CaptureDiagnostic diagnostic() const;
    void reset();
};
} // namespace tg
