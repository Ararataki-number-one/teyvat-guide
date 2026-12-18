// Standalone interactive test for the R8 World layered renderer.
// It creates two windows on separate threads, both owned by this test.
// It never attempts to find, move, click or send input to a game window.
#include "../overlay/overlay_win.cpp"
#include <dwmapi.h>
#include <atomic>
#include <iostream>
#include <thread>

namespace {
constexpr UINT ready_msg=WM_APP+31, failure_msg=WM_APP+32;
constexpr int cx=230,cy=135,radius=35;
struct Events {int marked{},clear{},drag{},wheel{};bool ready{},failure{};} got;
void status(HWND hwnd) {
    wchar_t title[196]{};
    std::swprintf(title,std::size(title),L"TeyvatGuide QA: %ls | painted clicks=%d blank clicks=%d drag=%d wheel=%d",
        got.failure?L"ERROR":got.ready?L"ready":L"waiting",got.marked,got.clear,got.drag,got.wheel);
    SetWindowTextW(hwnd,title);InvalidateRect(hwnd,nullptr,TRUE);
}
LRESULT CALLBACK host_events(HWND hwnd,UINT message,WPARAM w,LPARAM l) {
    if(message==ready_msg || message==failure_msg) {
        got.ready=message==ready_msg;got.failure=!got.ready;status(hwnd);return 0;
    }
    if(message==WM_LBUTTONDOWN) {
        int x=short(LOWORD(l)),y=short(HIWORD(l));
        if((x-cx)*(x-cx)+(y-cy)*(y-cy)<radius*radius) ++got.marked;
        else ++got.clear;
        status(hwnd);return 0;
    }
    if(message==WM_MOUSEMOVE && (w&MK_LBUTTON)) {++got.drag;status(hwnd);return 0;}
    if(message==WM_MOUSEWHEEL) {++got.wheel;status(hwnd);return 0;}
    if(message==WM_PAINT) {
        PAINTSTRUCT p{};auto dc=BeginPaint(hwnd,&p);
        RECT area{20,18,440,75};
        DrawTextW(dc,L"Click the blue circle and the blank space, drag, then scroll. The title shows what reached this underlying window.",
                  -1,&area,DT_WORDBREAK);
        EndPaint(hwnd,&p);return 0;
    }
    if(message==WM_DESTROY) {PostQuitMessage(got.failure?1:0);return 0;}
    return DefWindowProcW(hwnd,message,w,l);
}
}
int wmain(int argc,wchar_t **argv) {
    const bool probe=argc==2 && std::wstring_view(argv[1])==L"--probe";
    if(argc>1 && !probe) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc=host_events;wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=L"TeyvatGuide.QA.InputReceiver.v1";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    if(!RegisterClassW(&wc)) return 1;
    auto host=CreateWindowExW(0,wc.lpszClassName,L"TeyvatGuide QA",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU,
                              CW_USEDEFAULT,CW_USEDEFAULT,480,260,nullptr,nullptr,wc.hInstance,nullptr);
    if(!host) return 1;
    if(probe) {
        if(!SetWindowPos(host,HWND_TOPMOST,24,48,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW)) return 1;
        UpdateWindow(host);
        DwmFlush();
    } else ShowWindow(host,SW_SHOW);
    std::jthread painter([host,probe](std::stop_token stop) {
        try {
            tg::check(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED));
            struct Uninit {~Uninit(){CoUninitialize();}} uninit;
            tg::Device dev;
            tg::Layer symbol{true}; // production Layer, including the real D2D/ULW upload
            dev.init(MonitorFromWindow(host,MONITOR_DEFAULTTONEAREST));
            bool tested=false;
            bool before_ink=false,before_blank=false;
            if(probe) {
                POINT origin{};
                if(!ClientToScreen(host,&origin)) throw std::runtime_error("QA origin");
                POINT ink{origin.x+cx,origin.y+cy},blank{origin.x+12,origin.y+100};
                const auto own=[&](POINT pt) {
                    auto result=WindowFromPoint(pt);
                    return result==host || (result && GetAncestor(result,GA_ROOT)==host);
                };
                before_ink=own(ink);before_blank=own(blank);
            }
            while(!stop.stop_requested()) {
                POINT origin{};RECT size{};
                if(!ClientToScreen(host,&origin) || !GetClientRect(host,&size)) break;
                if(symbol.place(dev,origin.x,origin.y,size.right,size.bottom)) {
                    symbol.begin();
                    symbol.dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx,cy),radius,radius),
                                           symbol.color(0x009ee4));
                    symbol.end();
                }
                if(!tested) {
                    auto ws=GetWindowLongPtrW(symbol.window,GWL_EXSTYLE);
                    constexpr LONG_PTR required=WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE;
                    auto data=static_cast<const std::uint8_t *>(symbol.upload_bits);
                    if((ws&required)!=required || (ws&WS_EX_NOREDIRECTIONBITMAP) ||
                       !IsWindowVisible(symbol.window) || GetWindowThreadProcessId(host,nullptr)==GetCurrentThreadId() ||
                       !data || data[3]!=0 || data[std::size_t(4)*(cy*symbol.w+cx)+3]!=255)
                        throw std::runtime_error("alpha, style or separate-thread check failed");
                    if(probe) {
                        POINT ink{origin.x+cx,origin.y+cy}, blank{origin.x+12,origin.y+100};
                        DwmFlush();
                        const auto classify=[&](POINT pt) {
                            auto result=WindowFromPoint(pt);
                            if(result==host || (result && GetAncestor(result,GA_ROOT)==host)) return "underlay";
                            if(result==symbol.window) return "overlay";
                            return "neither";
                        };
                        const std::string_view ink_hit=classify(ink),blank_hit=classify(blank);
                        std::cout<<"fixture alpha=verified separate_threads=yes baseline_opaque="
                                 <<(before_ink?"underlay":"neither")<<" baseline_transparent="
                                 <<(before_blank?"underlay":"neither")<<" opaque_hit="<<ink_hit
                                 <<" transparent_hit="<<blank_hit<<std::endl;
                        PostMessageW(host,before_ink&&before_blank&&ink_hit=="underlay"&&blank_hit=="underlay"
                                     ?ready_msg:failure_msg,0,0);
                        PostMessageW(host,WM_CLOSE,0,0);
                        break;
                    }
                    tested=true;PostMessageW(host,ready_msg,0,0);
                }
                MSG m{};
                while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {
                    TranslateMessage(&m);DispatchMessageW(&m);
                }
                Sleep(30);
            }
        } catch(const std::exception &e) {std::cerr<<e.what()<<'\n';PostMessageW(host,failure_msg,0,0);if(probe) PostMessageW(host,WM_CLOSE,0,0);}
    });
    MSG m{};
    while(GetMessageW(&m,nullptr,0,0)>0) {TranslateMessage(&m);DispatchMessageW(&m);}
    return int(m.wParam);
}
