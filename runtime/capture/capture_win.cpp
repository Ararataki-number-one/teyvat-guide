#include "capture.hpp"
#include "wgc_abi.hpp"
#include "sampled_regions.hpp"
#include <dxgi1_6.h>
#include <dwmapi.h>
#include <cstring>
#include <cwchar>
#include <chrono>
#include <utility>

namespace tg {
using Microsoft::WRL::ComPtr;
namespace {
double steady_now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
double qpc_time(std::int64_t value,bool time_span=false) {
    LARGE_INTEGER now{},freq{};
    if(value<=0 || !QueryPerformanceCounter(&now) || !QueryPerformanceFrequency(&freq) ||
       freq.QuadPart<=0) return -1.;
    double captured=time_span?value*1e-7:double(value)/freq.QuadPart;
    double delay=double(now.QuadPart)/freq.QuadPart-captured;
    return delay<-.003 ? -1. : steady_now()-std::max(0.,delay);
}
HRESULT last_error(HRESULT otherwise=E_FAIL) {
    auto e=GetLastError();
    return e?HRESULT_FROM_WIN32(e):otherwise;
}
bool privilege(HRESULT hr) {
    return hr==E_ACCESSDENIED || hr==HRESULT_FROM_WIN32(ERROR_PRIVILEGE_NOT_HELD);
}
bool elevation(HANDLE proc,bool &elevated) {
    HANDLE token{};
    if(!OpenProcessToken(proc,TOKEN_QUERY,&token)) return false;
    TOKEN_ELEVATION value{};
    DWORD size{};
    const bool ok=GetTokenInformation(token,TokenElevation,&value,sizeof(value),&size)!=FALSE;
    CloseHandle(token);
    elevated=value.TokenIsElevated!=0;
    return ok && size==sizeof(value);
}
bool elevation_mismatch(HWND window,DWORD pid) {
    DWORD verified=0;
    if(!GetWindowThreadProcessId(window,&verified) || verified!=pid) return false;
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!process) return false;
    bool us=false,them=false;
    bool result=elevation(GetCurrentProcess(),us) && elevation(process,them) && !us && them;
    CloseHandle(process);
    return result;
}
bool screen_geometry(HWND hwnd,HMONITOR monitor,DWORD pid,int w,int h,RECT &client,bool unobscured,
                     const SampledRegions &samples) {
    if(!samples.valid) return false;
    DWORD now_pid{};
    if(GetForegroundWindow()!=hwnd || !GetWindowThreadProcessId(hwnd,&now_pid) || now_pid!=pid ||
       IsIconic(hwnd) || !IsWindowVisible(hwnd)) return false;
    RECT size{};
    POINT origin{},far_corner{w,h};
    if(!GetClientRect(hwnd,&size) || size.left || size.top || size.right!=w || size.bottom!=h ||
       !ClientToScreen(hwnd,&origin) || !ClientToScreen(hwnd,&far_corner) ||
       far_corner.x-origin.x!=w || far_corner.y-origin.y!=h) return false;
    client={origin.x,origin.y,far_corner.x,far_corner.y};
    if(!unobscured) return true; // HWND-scoped WGC doesn't read overlapping windows.
    MONITORINFO info{sizeof(MONITORINFO)};
    RECT bounds{},cut{};
    if(!monitor || !GetMonitorInfoW(monitor,&info) ||
       !IntersectRect(&cut,&info.rcMonitor,&client) || !EqualRect(&cut,&client) ||
       !GetWindowRect(hwnd,&bounds) || !IntersectRect(&cut,&bounds,&client) ||
       !EqualRect(&cut,&client)) return false;
    unsigned above=0;
    for(HWND top=GetTopWindow(nullptr);top && above++<4096;top=GetWindow(top,GW_HWNDNEXT)) {
        if(top==hwnd) return GetForegroundWindow()==hwnd;
        if(!IsWindowVisible(top) || IsIconic(top)) continue;
        DWORD cloaked=0;
        if(SUCCEEDED(DwmGetWindowAttribute(top,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked)
            continue;
        RECT box{};
        if(!GetWindowRect(top,&box)) return false;
        if(!samples.touches(client.left,client.top,box.left,box.top,box.right,box.bottom)) continue;
        DWORD owner{},affinity{};
        if(!GetWindowThreadProcessId(top,&owner) || !owner) return false;
        const bool known=GetWindowDisplayAffinity(top,&affinity)!=FALSE;
        const auto ex=static_cast<unsigned long>(GetWindowLongPtrW(top,GWL_EXSTYLE));
        const bool own=owner==GetCurrentProcessId();
        wchar_t klass[96]{};
        const bool visual=own && (ex&WS_EX_NOREDIRECTIONBITMAP) &&
            GetClassNameW(top,klass,96)>0 && !std::wcscmp(klass,passive_composition_class);
        if(!safe_overlap(own,known,affinity,ex,visual,
                         visual?static_cast<unsigned long>(GetWindowLongPtrW(top,GWL_STYLE)):0)) return false;
    }
    return false;
}
bool forbidden(HRESULT hr) {
    return hr==E_ACCESSDENIED || hr==DXGI_ERROR_ACCESS_DENIED ||
           hr==HRESULT_FROM_WIN32(ERROR_ACCESS_DISABLED_BY_POLICY) ||
           hr==HRESULT_FROM_WIN32(ERROR_PRIVILEGE_NOT_HELD) ||
           hr==HRESULT_FROM_WIN32(ERROR_CANCELLED);
}
bool loss(HRESULT hr) {
    return hr==DXGI_ERROR_DEVICE_REMOVED || hr==DXGI_ERROR_DEVICE_RESET ||
           hr==DXGI_ERROR_DEVICE_HUNG || hr==DXGI_ERROR_DRIVER_INTERNAL_ERROR ||
           hr==DXGI_ERROR_ACCESS_LOST;
}
template<int W,int H>
void normalize(Buffer<W,H> &out,const Byte *base,int pitch,int w,int h,DXGI_FORMAT format) {
    const bool hdr=format==DXGI_FORMAT_R16G16B16A16_FLOAT;
    if constexpr(W==big_side && H==big_side) {
        // Center of output pixel i corresponds to (i+.5)*side/256-.5,
        // exactly matching the viewport scale/center used by projection.
        struct Sample {int i,j,f;};
        auto at=[](int i,int span) {
            const double pos=std::clamp((i+.5)*span/W-.5,0.,double(span-1));
            const int p=int(pos);
            return Sample{p,std::min(p+1,span-1),int((pos-p)*256+.5)};
        };
        std::array<Sample,W> xs;
        for(int x=0;x<W;++x) xs[x]=at(x,w);
        const std::array<Byte,65536> *lut=nullptr;
        if(hdr) {
            static const auto table=[] {
                std::array<Byte,65536> out{};
                for(int i=0;i<65536;++i) out[i]=hdr_to_sdr(std::uint16_t(i));
                return out;
            }();
            lut=&table;
        }
        for(int y=0;y<H;++y) {
            const auto yy=at(y,h);
            const Byte *a=base+std::size_t(yy.i)*pitch,*b=base+std::size_t(yy.j)*pitch;
            for(int x=0;x<W;++x) {
                const auto xx=xs[x];
                auto get=[&](const Byte *row,int u,int c)->int {
                    if(!lut) return row[4*u+c];
                    return (*lut)[reinterpret_cast<const std::uint16_t *>(row)[4*u+2-c]];
                };
                auto dest=out.at(x,y);
                for(int c=0;c<3;++c) {
                    int top=(256-xx.f)*get(a,xx.i,c)+xx.f*get(a,xx.j,c);
                    int bot=(256-xx.f)*get(b,xx.i,c)+xx.f*get(b,xx.j,c);
                    dest[c]=Byte(((256-yy.f)*top+yy.f*bot+32768)>>16);
                }
                dest[3]=255;
            }
        }
        return;
    }
    for(int y=0;y<H;++y) {
        auto src=base+std::size_t(y*h/H)*pitch;
        auto dst=out.at(0,y);
        if(!hdr && w==W) { std::memcpy(dst,src,4*W); continue; }
        for(int x=0;x<W;++x) {
            int u=x*w/W;
            if(hdr) {
                auto half=reinterpret_cast<const std::uint16_t *>(src)+4*u;
                dst[0]=hdr_to_sdr(half[2]); dst[1]=hdr_to_sdr(half[1]);
                dst[2]=hdr_to_sdr(half[0]); dst[3]=255;
            } else std::memcpy(dst,src+4*u,4);
            dst+=4;
        }
    }
}
struct Dib {
    HDC memory{};
    HBITMAP bmp{};
    HGDIOBJ old{};
    void *bits{};
    int w{},h{};
    void reset() {
        if(memory && old) SelectObject(memory,old);
        if(bmp) DeleteObject(bmp);
        if(memory) DeleteDC(memory);
        memory=nullptr; bmp=nullptr; old=nullptr; bits=nullptr;
    }
    ~Dib() { reset(); }
    template<int W,int H>
    bool read(HDC screen,int ox,int oy,Rect box,Buffer<W,H> &out) {
        if(!memory || w!=box.w || h!=box.h) {
            reset();
            BITMAPINFO fmt{};
            fmt.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
            fmt.bmiHeader.biWidth=w=box.w;
            fmt.bmiHeader.biHeight=-(h=box.h);
            fmt.bmiHeader.biPlanes=1;
            fmt.bmiHeader.biBitCount=32;
            fmt.bmiHeader.biCompression=BI_RGB;
            memory=CreateCompatibleDC(screen);
            bmp=CreateDIBSection(screen,&fmt,DIB_RGB_COLORS,&bits,nullptr,0);
            if(!memory || !bmp || !bits) {reset();return false;}
            old=SelectObject(memory,bmp);
            if(!old || old==HGDI_ERROR) {old=nullptr;reset();return false;}
        }
        if(!BitBlt(memory,0,0,w,h,screen,ox+box.x,oy+box.y,SRCCOPY)) return false;
        GdiFlush();
        normalize(out,static_cast<const Byte *>(bits),4*w,w,h,DXGI_FORMAT_B8G8R8A8_UNORM);
        return true;
    }
};
struct Staging {
    ComPtr<ID3D11Texture2D> texture;
    int w{},h{};
    DXGI_FORMAT format{};
    bool copy(ID3D11Device *device,ID3D11DeviceContext *ctx,ID3D11Texture2D *source,
              const D3D11_TEXTURE2D_DESC &desc,int ox,int oy,Rect box) {
        box.x+=ox; box.y+=oy;
        if(!box.fits(int(desc.Width),int(desc.Height))) return false;
        if(!texture || w!=box.w || h!=box.h || format!=desc.Format) {
            D3D11_TEXTURE2D_DESC target{};
            target.Width=w=box.w; target.Height=h=box.h;
            target.MipLevels=target.ArraySize=target.SampleDesc.Count=1;
            target.Format=format=desc.Format;
            target.Usage=D3D11_USAGE_STAGING; target.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device->CreateTexture2D(&target,nullptr,texture.ReleaseAndGetAddressOf()))) return false;
        }
        D3D11_BOX region{UINT(box.x),UINT(box.y),0,UINT(box.x+w),UINT(box.y+h),1};
        ctx->CopySubresourceRegion(texture.Get(),0,0,0,0,source,0,&region);
        return true;
    }
    template<int W,int H> bool read(ID3D11DeviceContext *ctx,Buffer<W,H> &out) {
        D3D11_MAPPED_SUBRESOURCE src{};
        if(FAILED(ctx->Map(texture.Get(),0,D3D11_MAP_READ,0,&src))) return false;
        normalize(out,static_cast<const Byte *>(src.pData),int(src.RowPitch),w,h,format);
        ctx->Unmap(texture.Get(),0);
        return true;
    }
};
} // namespace

ElevationPair capture_elevation(HWND game) {
    ElevationPair out;
    bool elevated{};
    if(elevation(GetCurrentProcess(),elevated)) out.self=elevated;
    DWORD who{};
    if(!game || GetForegroundWindow()!=game || !GetWindowThreadProcessId(game,&who) || !who) return out;
    HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,who);
    if(h){if(elevation(h,elevated)) out.game=elevated;CloseHandle(h);}
    return out;
}
class Capture::Impl {
public:
    HWND game{};
    HMONITOR monitor{};
    int width{},height{},misses{},losses{};
    UINT dpi{};
    DWORD pid{};
    bool eligible_desktop{},wgc_reached{};
    CaptureDiagnostic state{},elevation_cause{};
    CapturePhase phase{CapturePhase::none};
    Backend attempted{Backend::automatic};
    double desktop_since{-1};
    Backend retry{Backend::automatic};
    bool delivered{};
    RECT delivered_client{};
    Layout delivered_layout{};
    double wgc_source{-1},unchanged_source{-1};
    Backend current{Backend::automatic},requested{Backend::automatic};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIOutput> output;
    ComPtr<IDXGIOutputDuplication> duplication;
    DXGI_OUTPUT_DESC display{};
    wgc::WindowSession window;
    bool hdr{};
    std::array<Staging,4> roi;
    std::array<Dib,4> dib;
    void release_backend() {
        wgc_source=unchanged_source=-1;window.reset(); duplication.Reset();
        for(auto &s:roi) s.texture.Reset();
        for(auto &s:dib) s.reset();
        context.Reset();device.Reset();output.Reset();
        hdr=false; misses=0; current=Backend::automatic;
    }
    void reset() {
        release_backend();game=nullptr;monitor=nullptr;dpi=0;
        losses=0;retry=Backend::automatic;delivered=false;pid=0;
        attempted=Backend::automatic;eligible_desktop=false;desktop_since=-1.;state={};elevation_cause={};
    }
    HRESULT create_device() {
        // Enumerate outputs before creating D3D11: adapter 0 need not own the game's monitor.
        ComPtr<IDXGIFactory1> factory;
        HRESULT created=CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        if(FAILED(created)) return created;
        for(UINT i=0;;++i) {
            ComPtr<IDXGIAdapter1> adapter;
            if(FAILED(factory->EnumAdapters1(i,&adapter))) break;
            for(UINT j=0;;++j) {
                ComPtr<IDXGIOutput> candidate;
                if(FAILED(adapter->EnumOutputs(j,&candidate))) break;
                DXGI_OUTPUT_DESC info{};
                if(FAILED(candidate->GetDesc(&info)) || info.Monitor!=monitor) continue;
                output=candidate; display=info;
                ComPtr<IDXGIOutput6> ext;
                DXGI_OUTPUT_DESC1 d{};
                hdr=SUCCEEDED(output.As(&ext)) && SUCCEEDED(ext->GetDesc1(&d)) &&
                    d.ColorSpace==DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                return D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,
                    D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context);
            }
        }
        return E_FAIL;
    }
    HRESULT start(Backend which) {
        release_backend();
        current=which;
        wgc_reached=false;
        phase=which==Backend::wgc?CapturePhase::wgc_start:
              which==Backend::dxgi?CapturePhase::dxgi_start:CapturePhase::gdi_frame;
        if(which==Backend::gdi) return S_OK;
        auto hr_device=create_device();
        if(FAILED(hr_device)) return hr_device;
        if(which==Backend::wgc) {
            wgc_reached=true;
            return window.start(game,device.Get(),hdr?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_B8G8R8A8_UNORM);
        }
        if(display.Rotation!=DXGI_MODE_ROTATION_IDENTITY && display.Rotation!=DXGI_MODE_ROTATION_UNSPECIFIED)
            return DXGI_ERROR_UNSUPPORTED;
        ComPtr<IDXGIOutput5> output5;
        if(hdr && SUCCEEDED(output.As(&output5))) {
            DXGI_FORMAT formats[]{DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_B8G8R8A8_UNORM};
            HRESULT hr=output5->DuplicateOutput1(device.Get(),0,2,formats,&duplication);
            if(SUCCEEDED(hr) || forbidden(hr) || loss(hr)) return hr;
        }
        ComPtr<IDXGIOutput1> output1;
        if(FAILED(output.As(&output1))) return E_FAIL;
        return output1->DuplicateOutput(device.Get(),&duplication);
    }
    HRESULT pixels(const Layout &layout,CaptureFrame &frame,bool include_aux,bool probe,RECT client) {
        frame.big_fresh=false;
        POINT origin{client.left,client.top};
        const Rect big=bigmap_crop(width,height);
        // probe is already gated by the same SampledRegions used for occlusion.
        frame.big_crop=big;frame.client_width=width;frame.client_height=height;
        frame.time=steady_now();frame.big_time=frame.time;
        if(current==Backend::gdi) {
            phase=CapturePhase::gdi_frame;
            HDC screen=GetDC(nullptr);
            if(!screen) return E_FAIL;
            bool protected_window=false;
            auto open=[&] {
                DWORD affinity{};
                return GetWindowDisplayAffinity(game,&affinity)!=FALSE && affinity==WDA_NONE;
            };
            auto read=[&](Dib &staging,Rect box,auto &dest) {
                if(!open()) {protected_window=true;return false;}
                const bool ok=staging.read(screen,origin.x,origin.y,box,dest);
                if(!open()) {protected_window=true;return false;}
                return ok;
            };
            bool ok=read(dib[0],layout.map,frame.map) &&
                    (!include_aux || (read(dib[1],layout.prompt,frame.prompt) &&
                                      read(dib[2],layout.loot,frame.loot)));
            if(ok && probe) frame.big_fresh=read(dib[3],big,frame.big);
            ReleaseDC(nullptr,screen);
            if(protected_window) {frame.big_fresh=false;phase=CapturePhase::affinity;return E_ACCESSDENIED;}
            return ok?S_OK:E_FAIL;
        }
        ComPtr<ID3D11Texture2D> source;
        ComPtr<wgc::Frame> captured;
        HRESULT hr=S_OK;
        bool acquired=false;
        if(current==Backend::wgc) {
            phase=CapturePhase::wgc_frame;
            hr=window.newest(captured,source);
            if(hr!=S_OK) {wgc::close(captured);return hr;}
            std::int64_t ticks{};
            if(SUCCEEDED(captured->get_SystemRelativeTime(&ticks))) {
                const double stamp=qpc_time(ticks,true);
                if(stamp>=0.) frame.time=frame.big_time=stamp;
            }
            D3D11_TEXTURE2D_DESC actual{};
            source->GetDesc(&actual);
            if(int(actual.Width)!=window.size.width || int(actual.Height)!=window.size.height) {
                wgc::close(captured);return DXGI_ERROR_ACCESS_LOST;
            }
            RECT bounds{};
            auto valid=[&] {
                return valid_capture_origin(int(actual.Width),int(actual.Height),bounds.right-bounds.left,
                    bounds.bottom-bounds.top,client.left-bounds.left,client.top-bounds.top,width,height);
            };
            if((SUCCEEDED(DwmGetWindowAttribute(game,DWMWA_EXTENDED_FRAME_BOUNDS,&bounds,sizeof(bounds))) && valid()) ||
               (GetWindowRect(game,&bounds) && valid())) {
                origin={client.left-bounds.left,client.top-bounds.top};
            } else if(actual.Width==UINT(width) && actual.Height==UINT(height)) origin={0,0};
            else {wgc::close(captured);phase=CapturePhase::geometry;return E_ACCESSDENIED;}
        } else {
            phase=CapturePhase::dxgi_frame;
            DXGI_OUTDUPL_FRAME_INFO info{};
            ComPtr<IDXGIResource> resource;
            hr=duplication->AcquireNextFrame(5,&info,&resource);
            if(hr==DXGI_ERROR_WAIT_TIMEOUT) return S_FALSE;
            if(FAILED(hr)) return hr;
            acquired=true;
            if(info.ProtectedContentMaskedOut) {
                duplication->ReleaseFrame();phase=CapturePhase::masked;return E_ACCESSDENIED;
            }
            const double stamp=qpc_time(info.LastPresentTime.QuadPart);
            if(stamp<desktop_since || steady_now()-stamp>.12) {
                duplication->ReleaseFrame();return S_FALSE;
            }
            frame.time=frame.big_time=stamp;
            RECT check{};
            if(!IntersectRect(&check,&client,&display.DesktopCoordinates) || !EqualRect(&check,&client)) {
                duplication->ReleaseFrame();phase=CapturePhase::geometry;return E_ACCESSDENIED;
            }
            if(FAILED(resource.As(&source))) {duplication->ReleaseFrame();return E_FAIL;}
            origin.x-=display.DesktopCoordinates.left;
            origin.y-=display.DesktopCoordinates.top;
        }
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        bool ok=desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM ||
                desc.Format==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                desc.Format==DXGI_FORMAT_R16G16B16A16_FLOAT;
        Rect boxes[]{layout.map,layout.prompt,layout.loot};
        // Both WGC and DXGI take the same gate **before** copy and readback.
        // Submit all requested crops before the first potentially blocking Map.
        const int count=include_aux?3:1;
        for(int i=0;i<count && ok;++i)
            ok=roi[i].copy(device.Get(),context.Get(),source.Get(),desc,origin.x,origin.y,boxes[i]);
        const bool have_big=ok && probe && roi[3].copy(device.Get(),context.Get(),source.Get(),desc,
                                                     origin.x,origin.y,big);
        source.Reset();
        if(acquired) duplication->ReleaseFrame();
        wgc::close(captured);
        if(ok) ok=roi[0].read(context.Get(),frame.map) &&
                  (!include_aux || (roi[1].read(context.Get(),frame.prompt) &&
                                    roi[2].read(context.Get(),frame.loot)));
        if(ok && have_big) frame.big_fresh=roi[3].read(context.Get(),frame.big);
        return ok?S_OK:E_FAIL;
    }
    CaptureResult deny(CapturePhase where,HRESULT hr) {
        wgc_source=unchanged_source=-1;
        if(where==CapturePhase::geometry) {
            // Keep the selected backend. An ordinary obstruction is not a policy denial.
            desktop_since=steady_now();state={CaptureHealth::failed,where,hr};return CaptureResult::recovering;
        }
        state={CaptureHealth::denied,where,hr};return CaptureResult::denied;
    }
    CaptureResult grab(HWND target,const Layout &layout,CaptureFrame &frame,Backend preference,bool include_aux,bool probe) {
        unchanged_source=-1;frame.invalidate_aux();frame.big_fresh=false;
        RECT rc{};
        if(!target || GetForegroundWindow()!=target || IsIconic(target) || !GetClientRect(target,&rc)) {
            bool had_frames=delivered;
            reset();return had_frames?CaptureResult::recovering:CaptureResult::waiting;
        }
        DWORD affinity=0,who=0;
        SetLastError(0);
        if(!GetWindowDisplayAffinity(target,&affinity)) return deny(CapturePhase::affinity,last_error(E_ACCESSDENIED));
        if(affinity!=WDA_NONE) return deny(CapturePhase::affinity,E_ACCESSDENIED);
        if(!GetWindowThreadProcessId(target,&who) || !who) return deny(CapturePhase::geometry,E_ACCESSDENIED);
        auto mon=MonitorFromWindow(target,MONITOR_DEFAULTTONEAREST);
        auto current_dpi=GetDpiForWindow(target);
        if(target!=game || monitor!=mon || width!=rc.right || height!=rc.bottom ||
           dpi!=current_dpi || who!=pid || preference!=requested) {
            bool changed=game!=nullptr;
            reset(); game=target; monitor=mon; width=rc.right; height=rc.bottom; requested=preference;
            dpi=current_dpi;pid=who;
            if(changed) return CaptureResult::recovering;
        }
        const SampledRegions samples(layout,width,height,include_aux,probe);
        auto which=current==Backend::automatic?initial_backend(requested):current;
        if(retry!=Backend::automatic) {which=retry;retry=Backend::automatic;}
        for(;;) {
            attempted=which;
            RECT before{};
            if(!screen_geometry(game,monitor,pid,width,height,before,which!=Backend::wgc,samples))
                return deny(CapturePhase::geometry,E_ACCESSDENIED);
            // Desktop sampling is only reached by explicit choice or a positively
            // identified capability/elevation fallback. Both sides of the read
            // still require the exact foreground geometry and affinity proof.
            if(which!=Backend::wgc && desktop_since<0) desktop_since=steady_now();
            SetLastError(0);
            if(!GetWindowDisplayAffinity(target,&affinity) || affinity!=WDA_NONE)
                return deny(CapturePhase::affinity,last_error(E_ACCESSDENIED));
            const bool opening=current!=which;
            HRESULT hr=opening?start(which):S_OK;
            if(SUCCEEDED(hr)) hr=pixels(layout,frame,include_aux,samples.big,before);
            // GetDeviceRemovedReason may enrich a generic staging failure.
            // It cannot override an explicit affinity, mask or denial check.
            if(device && !forbidden(hr)) {
                auto reason=device->GetDeviceRemovedReason();
                if(FAILED(reason)) hr=reason;
            }
            if(hr==S_OK) {
                RECT after{};
                SetLastError(0);
                if(!GetWindowDisplayAffinity(target,&affinity))
                    return deny(CapturePhase::affinity,last_error(E_ACCESSDENIED));
                if(affinity!=WDA_NONE) return deny(CapturePhase::affinity,E_ACCESSDENIED);
                if(!screen_geometry(game,monitor,pid,width,height,after,which!=Backend::wgc,samples) ||
                   !EqualRect(&before,&after))
                    return deny(CapturePhase::geometry,E_ACCESSDENIED);
                state=elevation_cause.health==CaptureHealth::elevated_fallback && which!=Backend::wgc?
                    elevation_cause:CaptureDiagnostic{CaptureHealth::ok,phase,S_OK};
                frame.aux_fresh=include_aux;misses=losses=0;delivered=true;
                wgc_source=which==Backend::wgc?frame.time:-1;
                delivered_layout=layout;delivered_client=after;
                return CaptureResult::fresh;
            }
            if(hr==S_FALSE) {
                // Only TryGetNextFrame returning no new WGC image in the
                // same live session can attest the last source. Revalidate
                // affinity, HWND, PID, dimensions, screen rectangle and
                // layout. Desktop timeout and first-frame waits never qualify.
                if(which==Backend::wgc && phase==CapturePhase::wgc_frame && wgc_source>=0 && delivered) {
                    RECT after{};
                    if(!GetWindowDisplayAffinity(target,&affinity) || affinity!=WDA_NONE)
                        return deny(CapturePhase::affinity,E_ACCESSDENIED);
                    if(!screen_geometry(game,monitor,pid,width,height,after,false,samples) ||
                       !EqualRect(&before,&after) || !EqualRect(&after,&delivered_client) ||
                       GetDpiForWindow(game)!=dpi || MonitorFromWindow(game,MONITOR_DEFAULTTONEAREST)!=monitor)
                        return deny(CapturePhase::geometry,E_ACCESSDENIED);
                    if(layout==delivered_layout) unchanged_source=wgc_source;
                }
                if(which!=Backend::wgc || (delivered || wait_without_rebuild(false,++misses))) {
                    if(state.health!=CaptureHealth::elevated_fallback) state={CaptureHealth::ok,phase,S_FALSE};
                    return CaptureResult::waiting;
                }
                release_backend();retry=which;state={CaptureHealth::failed,phase,HRESULT_FROM_WIN32(ERROR_TIMEOUT)};
                return CaptureResult::recovering;
            }
            if(phase==CapturePhase::geometry || phase==CapturePhase::affinity) return deny(phase,hr);
            if(phase==CapturePhase::masked) {
                // ReleaseFrame was called before any pixel access. Do not
                // reinterpret an output-wide protection bit as a WDA verdict
                // about this HWND or as authorization to switch capture APIs.
                DWORD verified{};
                const bool open=GetWindowDisplayAffinity(target,&verified)!=FALSE && verified==WDA_NONE;
                const auto blocked=desktop_failure_policy(requested,eligible_desktop,open,true,false);
                if(blocked.result==CaptureResult::denied)
                    return deny(open ? CapturePhase::masked : CapturePhase::affinity,hr);
            }
            const bool had_frames=delivered;delivered=false;
            release_backend();
            if(which==Backend::wgc && wgc_reached && privilege(hr) && phase!=CapturePhase::geometry &&
               requested==Backend::automatic) {
                RECT verified{};
                const bool affinity_open=GetWindowDisplayAffinity(target,&affinity) && affinity==WDA_NONE;
                const bool unobscured=screen_geometry(game,monitor,pid,width,height,verified,true,samples) &&
                                       EqualRect(&before,&verified);
                const bool mismatch=affinity_open && unobscured && elevation_mismatch(target,pid);
                if(!affinity_open) return deny(CapturePhase::affinity,E_ACCESSDENIED);
                if(!unobscured) return deny(CapturePhase::geometry,E_ACCESSDENIED);
                eligible_desktop=elevated_fallback_allowed(affinity_open,mismatch,privilege(hr),unobscured);
                if(!eligible_desktop) return deny(phase,hr);
                elevation_cause={CaptureHealth::elevated_fallback,phase,hr};
                desktop_since=steady_now();
                if(had_frames) {retry=Backend::dxgi;return CaptureResult::recovering;}
                which=Backend::dxgi;continue;
            }
            if(requested==Backend::automatic && which==Backend::wgc && opening &&
               (hr==E_NOINTERFACE || hr==E_NOTIMPL || hr==REGDB_E_CLASSNOTREG || hr==DXGI_ERROR_UNSUPPORTED)) {
                eligible_desktop=true;desktop_since=steady_now();which=Backend::dxgi;continue;
            }
            if(loss(hr)) ++losses;
            auto plan=recovery(requested,which,forbidden(hr),loss(hr),losses);
            if(plan.result==CaptureResult::denied) return deny(phase,hr);
            state={CaptureHealth::failed,phase,hr};
            if(plan.result==CaptureResult::recovering) {retry=plan.retry;return plan.result;}
            // GDI is the last fallback only after an already-authorized
            // DXGI path was unavailable, not after any access/mask denial.
            const bool capability=(hr==DXGI_ERROR_UNSUPPORTED || hr==E_NOTIMPL ||
                                   hr==E_NOINTERFACE || hr==REGDB_E_CLASSNOTREG ||
                                   hr==DXGI_ERROR_NOT_CURRENTLY_AVAILABLE ||
                                   hr==DXGI_ERROR_NOT_FOUND);
            if(which==Backend::dxgi && opening && capability && eligible_desktop &&
               requested==Backend::automatic) {
                DWORD verified{};
                const bool open=GetWindowDisplayAffinity(target,&verified)!=FALSE && verified==WDA_NONE;
                const auto fallback=desktop_failure_policy(requested,eligible_desktop,open,false,true);
                if(fallback.result==CaptureResult::denied) return deny(CapturePhase::affinity,E_ACCESSDENIED);
                if(fallback.retry==Backend::gdi) {
                    if(had_frames) {retry=fallback.retry;return CaptureResult::recovering;}
                    which=fallback.retry;continue;
                }
            }
            return plan.result;
        }
    }
};

Capture::Capture():impl_(std::make_unique<Impl>()) {}
Capture::~Capture()=default;
CaptureResult Capture::grab(HWND game,const Layout &l,CaptureFrame &f,Backend b,bool include_aux,bool probe) {
    return impl_->grab(game,l,f,b,include_aux,probe);
}
double Capture::unchanged_wgc_source() const {return impl_->unchanged_source;}
Backend Capture::backend() const { return impl_->current==Backend::automatic?impl_->attempted:impl_->current; }
CaptureDiagnostic Capture::diagnostic() const {return impl_->state;}
void Capture::reset() {impl_->reset();}
} // namespace tg
