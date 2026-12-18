#include "overlay.hpp"
#include "hud_model.hpp"
#include "flagship_ux.hpp"
#include "map_render_model.hpp"
#include "world_pin_gate.hpp"
#include "alpha_damage.hpp"
#include "map_pin_art.hpp"
#include "app/route_index.hpp"
#include <d3d11.h>
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <stdexcept>
#include <string>
#include <cwchar>
#include <cstring>
#include <windowsx.h>

namespace tg {
namespace {
using Microsoft::WRL::ComPtr;
using D2D1::ColorF;
using D2D1::Point2F;
using D2D1::RectF;
void check(HRESULT hr) {
    if(FAILED(hr)) throw std::runtime_error("DirectComposition / D2D failure: "+std::to_string(hr));
}
std::wstring wide(std::string_view s) {
    if(s.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    if(n<=0) return {};
    std::wstring out(n,0);
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),out.data(),n);
    return out;
}
LRESULT CALLBACK pass_through(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_NCHITTEST) return HTTRANSPARENT;
    if(msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if(msg==WM_ERASEBKGND) return 1;
    return DefWindowProcW(w,msg,wp,lp);
}
// An original ox seal, a tapered horn and small beetle crest. The paths
// are device-factory resources, not reconstructed while the camera is moving.
struct Seals {
    ComPtr<ID2D1PathGeometry> face,horn,fringe,beetle,flame,star,pin_tip;
    void init(ID2D1Factory1 *factory) {
        auto path=[&](ComPtr<ID2D1PathGeometry> &dest,float x,float y,auto draw) {
            check(factory->CreatePathGeometry(&dest));
            ComPtr<ID2D1GeometrySink> g;
            check(dest->Open(&g));g->BeginFigure(Point2F(x,y),D2D1_FIGURE_BEGIN_FILLED);
            auto curve=[&](float ax,float ay,float bx,float by,float cx,float cy) {
                g->AddBezier(D2D1::BezierSegment(Point2F(ax,ay),Point2F(bx,by),Point2F(cx,cy)));
            };
            draw(curve);
            g->EndFigure(D2D1_FIGURE_END_CLOSED);check(g->Close());
        };
        check(factory->CreatePathGeometry(&pin_tip));
        ComPtr<ID2D1GeometrySink> tip;
        check(pin_tip->Open(&tip));
        tip->BeginFigure(Point2F(-5.5f,-1.f),D2D1_FIGURE_BEGIN_FILLED);
        tip->AddLine(Point2F(0.f,7.5f));tip->AddLine(Point2F(5.5f,-1.f));
        tip->EndFigure(D2D1_FIGURE_END_CLOSED);check(tip->Close());
        // A reusable five-point glint. No font fallback or per-frame path
        // allocation for the two celebratory pupils.
        check(factory->CreatePathGeometry(&star));
        ComPtr<ID2D1GeometrySink> glint;
        check(star->Open(&glint));
        glint->BeginFigure(Point2F(0,-3.8f),D2D1_FIGURE_BEGIN_FILLED);
        for(int i=1;i<10;++i) {
            const float angle=i*std::numbers::pi_v<float>/5.f;
            const float radius=i%2?1.85f:3.8f;
            glint->AddLine(Point2F(radius*std::sin(angle),-radius*std::cos(angle)));
        }
        glint->EndFigure(D2D1_FIGURE_END_CLOSED);check(glint->Close());
        path(horn,7,-7,[](auto c){
            c(14,-8,17,-13,18,-20);c(23,-13,19,-3,10,-2);c(8,-2,7,-4,7,-7);
        });
        path(face,0,-13,[](auto c){
            c(8,-13,16,-8,15,0);c(14,10,9,15,0,15);
            c(-9,15,-14,10,-15,0);c(-16,-8,-8,-13,0,-13);
        });
        path(fringe,-11,-8,[](auto c){
            c(-8,-12,-5,-14,-1,-14);c(-4,-16,-5,-17,-6,-17);
            c(1,-18,9,-16,12,-9);c(6,-10,5,-7,1,-5);c(1,-7,0,-8,-1,-9);
            c(-4,-7,-7,-7,-11,-8);
        });
        path(beetle,0,-5,[](auto c){
            c(-1,-9,-5,-10,-5,-10);c(-5,-8,-4,-6,-3,-5);
            c(-10,-4,-9,8,0,9);c(9,8,10,-4,3,-5);
            c(4,-6,5,-8,5,-10);c(5,-10,1,-9,0,-5);
        });
        path(flame,0,-9,[](auto c){
            c(1,-4,-7,-4,-7,2);c(-7,10,7,10,7,1);
            c(7,-1,6,-3,5,-4);c(5,-2,4,-1,3,-1);c(4,-6,1,-8,0,-9);
        });
    }
};
enum class Sprite : unsigned { happy,sleepy,celebrate,beetle,hero };
struct Device {
    ComPtr<ID3D11Device> d3d;
    ComPtr<IDXGIFactory2> dxgi;
    ComPtr<IDCompositionDevice> comp;
    ComPtr<ID2D1Factory1> factory;
    ComPtr<ID2D1Device> d2d;
    ComPtr<IDWriteFactory> text;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteTextFormat> normal,title,small,label,tiny,badge,center_small,center_label,hint,right_tiny;
    ComPtr<ID2D1StrokeStyle> dashed;
    Seals seals;
    // Each slot, including failed loads, is resolved at most once per D2D
    // device. Its contexts share device-dependent bitmap resources.
    std::array<ComPtr<ID2D1Bitmap1>,5> sprites;
    bool sprites_ready{},map_icons_ready{};
    std::array<ComPtr<ID2D1Bitmap1>,9> map_icons;
    HMONITOR display{};
    void init(HMONITOR mon) {
        display=mon;
        check(CreateDXGIFactory1(IID_PPV_ARGS(&dxgi)));
        ComPtr<IDXGIAdapter1> selected;
        for(UINT i=0;!selected;++i) {
            ComPtr<IDXGIAdapter1> a;
            if(FAILED(dxgi->EnumAdapters1(i,&a))) break;
            for(UINT j=0;;++j) {
                ComPtr<IDXGIOutput> out;
                DXGI_OUTPUT_DESC desc{};
                if(FAILED(a->EnumOutputs(j,&out))) break;
                if(SUCCEEDED(out->GetDesc(&desc)) && desc.Monitor==mon) {selected=a;break;}
            }
        }
        check(D3D11CreateDevice(selected.Get(),selected?D3D_DRIVER_TYPE_UNKNOWN:D3D_DRIVER_TYPE_HARDWARE,
            nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&d3d,nullptr,nullptr));
        ComPtr<IDXGIDevice> gpu;
        check(d3d.As(&gpu));
        check(DCompositionCreateDevice(gpu.Get(),IID_PPV_ARGS(&comp)));
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,IID_PPV_ARGS(&factory)));
        seals.init(factory.Get());
        const auto dots=D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,D2D1_LINE_JOIN_ROUND,1.f,D2D1_DASH_STYLE_DASH,0.f);
        check(static_cast<ID2D1Factory*>(factory.Get())->CreateStrokeStyle(&dots,nullptr,0,&dashed));
        check(factory->CreateDevice(gpu.Get(),&d2d));
        check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                                  reinterpret_cast<IUnknown **>(text.GetAddressOf())));
        auto font=[&](ComPtr<IDWriteTextFormat> &out,float px,DWRITE_FONT_WEIGHT weight) {
            check(text->CreateTextFormat(L"Microsoft YaHei UI",nullptr,weight,DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,px,L"zh-CN",&out));
            out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        };
        font(normal,15,DWRITE_FONT_WEIGHT_NORMAL); font(title,17,DWRITE_FONT_WEIGHT_SEMI_BOLD);
        font(small,13,DWRITE_FONT_WEIGHT_NORMAL);
        font(label,15,DWRITE_FONT_WEIGHT_SEMI_BOLD);
        font(tiny,12,DWRITE_FONT_WEIGHT_NORMAL);font(badge,10,DWRITE_FONT_WEIGHT_BOLD);
        font(center_small,13,DWRITE_FONT_WEIGHT_NORMAL);
        font(center_label,14.5f,DWRITE_FONT_WEIGHT_SEMI_BOLD);
        for(auto f:{center_small.Get(),center_label.Get()}) {
            check(f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
            check(f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
        }
        font(right_tiny,12,DWRITE_FONT_WEIGHT_NORMAL);
        check(right_tiny->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING));
        check(right_tiny->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
        font(hint,13,DWRITE_FONT_WEIGHT_NORMAL);
        check(hint->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR));
        check(hint->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP));
        check(hint->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,19.f,14.f));
        ComPtr<IDWriteInlineObject> ellipsis;
        check(text->CreateEllipsisTrimmingSign(hint.Get(),&ellipsis));
        const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
        check(hint->SetTrimming(&trim,ellipsis.Get()));
        label->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        tiny->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        badge->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        badge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        small->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        title->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        // WebP support depends on a WIC decoder installed by Windows.
        CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
    }
};
struct Layer {
    HWND window{};
    int w{},h{},x{INT_MAX},y{INT_MAX};
    // Verified affinity is mandatory before every first publication, including DComp.
    bool require_exclusion{true},affinity_verified{};
    bool shown{},excluded{};BYTE opacity{255},published_opacity{};
    bool layered; // starts on the requested backend; verified legacy fallback latches per layer
    // CPU transfer buffers are allocated only on a legacy surface, never in DComp mode.
    HDC upload_dc{};
    HBITMAP upload_bitmap{};
    HGDIOBJ upload_previous{};
    void *upload_bits{};
    AlphaTiles drawing_ink,painted_ink;
    bool partial_upload{true};
    std::wstring last_title;
    ComPtr<ID3D11DeviceContext> copy_context;
    ComPtr<ID3D11Texture2D> color_target,staging;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<IDCompositionDevice> composition;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionEffectGroup> opacity_group;
    bool tree_dirty{};
    ComPtr<IDCompositionVisual> visual;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<ID2D1Bitmap1> bitmap;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1LinearGradientBrush> crimson,ember,glass_warm,glass_cool;
    void glass_tint(ComPtr<ID2D1LinearGradientBrush> &out,UINT tint) {
        const D2D1_GRADIENT_STOP stops[]={{0.f,ColorF(tint,.28f)},{.7f,ColorF(tint,0.f)}};
        auto rt=static_cast<ID2D1RenderTarget*>(dc.Get());
        ComPtr<ID2D1GradientStopCollection> colors;
        check(rt->CreateGradientStopCollection(stops,2,D2D1_GAMMA_2_2,D2D1_EXTEND_MODE_CLAMP,&colors));
        auto props=D2D1::LinearGradientBrushProperties(Point2F(0,0),Point2F(0,1));
        check(rt->CreateLinearGradientBrush(&props,nullptr,colors.Get(),&out));
    }
    void gradient(ComPtr<ID2D1LinearGradientBrush> &dst,float top,float bottom,UINT a,UINT b,UINT c) {
        const D2D1_GRADIENT_STOP stops[]={{0.f,ColorF(a)},{.57f,ColorF(b)},{1.f,ColorF(c)}};
        ComPtr<ID2D1GradientStopCollection> colors;
        auto rt=static_cast<ID2D1RenderTarget*>(dc.Get());
        check(rt->CreateGradientStopCollection(stops,3,D2D1_GAMMA_2_2,D2D1_EXTEND_MODE_CLAMP,&colors));
        auto props=D2D1::LinearGradientBrushProperties(Point2F(0,top),Point2F(0,bottom));
        check(rt->CreateLinearGradientBrush(&props,nullptr,colors.Get(),&dst));
    }
    explicit Layer(bool alpha=false):layered(alpha){}
    Layer(const Layer&)=delete;
    ~Layer() { reset(); }
    void reset() {
        hide();
        if(dc) dc->SetTarget(nullptr);
        crimson.Reset();ember.Reset();glass_warm.Reset();glass_cool.Reset();brush.Reset(); bitmap.Reset(); dc.Reset();
        opacity_group.Reset();visual.Reset(); target.Reset(); chain.Reset();composition.Reset();tree_dirty=false;published_opacity=0;
        staging.Reset();color_target.Reset();copy_context.Reset();
        if(upload_previous) SelectObject(upload_dc,upload_previous);
        if(upload_bitmap) DeleteObject(upload_bitmap);
        if(upload_dc) DeleteDC(upload_dc);
        upload_previous=nullptr;upload_bitmap=nullptr;upload_dc=nullptr;upload_bits=nullptr;
        drawing_ink.reset();painted_ink.reset();partial_upload=true;last_title.clear();
        if(window) DestroyWindow(window);
        window=nullptr; w=h=0; shown=excluded=affinity_verified=false; x=y=INT_MAX;
    }
    // Only HWNDs constructed and owned by this Layer. Never a game HWND.
    // Policy changes first hide the old pixels. A failed transition never
    // reuses a previously successful value, nor leaves an interactive proxy.
    bool apply_affinity(bool exclude,bool before_show=false) {
        require_exclusion=exclude;
        if(!window) return true; // place() checks new/recreated HWNDs before first publication
        if(affinity_verified && excluded==exclude && !before_show) return true;
        if(affinity_verified && excluded!=exclude) hide();
        affinity_verified=excluded=false;
        const DWORD wanted=exclude?0x11u:WDA_NONE;
        DWORD actual{};
        affinity_verified=SetWindowDisplayAffinity(window,wanted)!=FALSE &&
            GetWindowDisplayAffinity(window,&actual)!=FALSE && actual==wanted;
        excluded=affinity_verified && exclude;
        if(!affinity_verified) hide();
        return affinity_verified;
    }
    // This changes how we publish ONLY our own guidance pixels. It does
    // not select/circumvent any capture backend or copy the game window.
    void prefer_compat() {hide();reset();layered=true;}
    bool policy(bool exclude) {
        if(apply_affinity(exclude))return true;
        if(layered)return false;
        prefer_compat(); // next place() creates and verifies the new hidden HWND
        return true;
    }
    void create(Device &dev,int width,int height) {
        reset(); w=width;h=height;
        const wchar_t *name=layered?L"TeyvatGuide.PassiveMap.v2":passive_composition_class;
        WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);wc.lpfnWndProc=pass_through;
        wc.lpszClassName=name;
        if(!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)
            throw std::runtime_error("cannot register overlay");
        // Windows only guarantees cross-thread mouse pass-through for a
        // layered + transparent window. HTTRANSPARENT alone is same-thread.
        // Never combine the layered style with DComp's NOREDIRECTIONBITMAP path.
        DWORD style=WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|
            WS_EX_TRANSPARENT|(layered?WS_EX_LAYERED:WS_EX_NOREDIRECTIONBITMAP);
        DWORD window_style=WS_POPUP|WS_DISABLED; // dedicated input proxy is created separately
        window=CreateWindowExW(style,name,L"",window_style,0,0,w,h,nullptr,nullptr,wc.hInstance,this);
        if(!window) throw std::runtime_error("cannot create overlay");
        // HWND remains hidden until place() sets AND reads back the resolved policy.
        ComPtr<IDXGISurface> surface;
        if(layered) {
            // Render only our own transparent pixels; no game/desktop pixels
            // ever enter this bitmap. BGRA stays premultiplied through User32.
            D3D11_TEXTURE2D_DESC d{};
            d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.BindFlags=D3D11_BIND_RENDER_TARGET;
            check(dev.d3d->CreateTexture2D(&d,nullptr,&color_target));
            check(color_target.As(&surface));
            dev.d3d->GetImmediateContext(&copy_context);
            d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            check(dev.d3d->CreateTexture2D(&d,nullptr,&staging));

            BITMAPINFO info{};
            info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth=w;info.bmiHeader.biHeight=-h;
            info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
            info.bmiHeader.biCompression=BI_RGB;
            upload_dc=CreateCompatibleDC(nullptr);
            if(upload_dc) upload_bitmap=CreateDIBSection(upload_dc,&info,DIB_RGB_COLORS,&upload_bits,nullptr,0);
            if(!upload_dc || !upload_bitmap || !upload_bits)
                throw std::runtime_error("cannot allocate click-through map bitmap");
            auto selected=SelectObject(upload_dc,upload_bitmap);
            if(!selected || selected==HGDI_ERROR)
                throw std::runtime_error("cannot select click-through map bitmap");
            upload_previous=selected;
            // Sparse updates are permitted from the first draw. New DIB
            // pixels not explicitly touched must nonetheless be transparent.
            std::memset(upload_bits,0,std::size_t(w)*h*4);
            drawing_ink.reset(w,h);painted_ink.reset(w,h);
        } else {
            DXGI_SWAP_CHAIN_DESC1 d{};
            d.Width=w; d.Height=h; d.Format=DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count=1;
            d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT; d.BufferCount=2;
            d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; d.Scaling=DXGI_SCALING_STRETCH;
            d.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
            check(dev.dxgi->CreateSwapChainForComposition(dev.d3d.Get(),&d,nullptr,&chain));
            check(dev.comp->CreateTargetForHwnd(window,TRUE,&target));
            composition=dev.comp;tree_dirty=true;
            check(dev.comp->CreateVisual(&visual)); check(visual->SetContent(chain.Get()));
            check(dev.comp->CreateEffectGroup(&opacity_group)); check(visual->SetEffect(opacity_group.Get()));
            check(target->SetRoot(visual.Get()));
            check(chain->GetBuffer(0,IID_PPV_ARGS(&surface)));
        }
        check(dev.d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc));
        auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        check(dc->CreateBitmapFromDxgiSurface(surface.Get(),&props,&bitmap));
        dc->SetTarget(bitmap.Get());dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        check(dc->CreateSolidColorBrush(ColorF(0xffffff),&brush));
        gradient(crimson,-20,-2,0xff6e54,0xd92b28,0x7d151b);
        gradient(ember,-13,15,0xff936c,0xe8453c,0x84273f);
        glass_tint(glass_warm,0x2c2438);glass_tint(glass_cool,0x1d3547);
    }
    bool place(Device &dev,int px,int py,int width,int height) {
        bool dirty=!window || w!=width || h!=height;
        if(dirty) {
            try {create(dev,width,height);}
            catch(const std::exception &) {
                if(layered || FAILED(dev.d3d->GetDeviceRemovedReason()))throw;
                prefer_compat();create(dev,width,height);
            }
        }
        if(!apply_affinity(require_exclusion,!shown)){
            if(layered)throw std::runtime_error("cannot verify overlay display affinity");
            prefer_compat();create(dev,width,height);dirty=true;
            if(!apply_affinity(require_exclusion,true))
                throw std::runtime_error("cannot verify compatibility overlay display affinity");
        }
        if(x!=px || y!=py || !shown) {
            x=px;y=py;
            // Reposition only when the new buffer is ready.
            hide();dirty=true;
        }
        return dirty;
    }
    // Only used on the dedicated input proxy. Visual layers remain click-through even
    // when a colored route/tooltip spans an arbitrary game control on another thread.
    bool set_interactive(bool enabled) noexcept {
        if(!window || !layered) return false;
        const LONG_PTR old=GetWindowLongPtrW(window,GWL_EXSTYLE);
        auto next=enabled?(old & ~LONG_PTR(WS_EX_TRANSPARENT)):(old | WS_EX_TRANSPARENT);
        if(old!=next) {
            SetLastError(0);
            if(!SetWindowLongPtrW(window,GWL_EXSTYLE,next) && GetLastError())
                return false;
            SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER|SWP_FRAMECHANGED);
        }
        return true;
    }
    void hide() { if(shown) {ShowWindow(window,SW_HIDE); shown=false;} }
    void begin(bool track_alpha=false) {
        if(layered) {
            drawing_ink.clear();
            if(!track_alpha) drawing_ink.full();
        }
        dc->BeginDraw();dc->SetTransform(D2D1::Matrix3x2F::Identity());dc->Clear(ColorF(0,0.f));
    }
    void damage(float l,float t,float r,float b) {if(layered) drawing_ink.add(l,t,r,b);}
    void damage(D2D1_RECT_F r) {damage(r.left-1.f,r.top-1.f,r.right+1.f,r.bottom+1.f);}
    void end() {
        if(!layered) try {
            check(dc->EndDraw());
            // No DIB, staging Map or ULW on the world/minimap path. D2D uses
            // physical pixel units with floating-point geometry on this buffer.
            if(opacity!=published_opacity || tree_dirty) {
                check(opacity_group->SetOpacity(opacity/255.f));tree_dirty=true;
            }
            check(chain->Present(0,0));
            check(composition->Commit());tree_dirty=false;published_opacity=opacity;
            if(!shown){
                if(!SetWindowPos(window,HWND_TOPMOST,x,y,w,h,SWP_NOACTIVATE|SWP_SHOWWINDOW))
                    throw std::runtime_error("cannot show passive composition visual");
                shown=true;
            }
            return;
        } catch(const std::exception &) {
            // No old pixels or proxy survive external renderer recovery. Retry
            // via the pre-existing publishing path ONLY after fresh WDA checks.
            prefer_compat();throw;
        }
        check(dc->EndDraw());
        // Preserve D2D draw order, but transfer only bounded current ink.
        // Areas which carried old ink and are now empty are cleared in RAM.
        // Deliberately publish synchronously: never queue an older viewport
        // for a later overlay tick or let editor alpha trail its hit grid.
        const auto transfer=drawing_ink.plan(painted_ink);
        const AlphaRect whole{0,0,w,h};
        const bool entire=transfer.copy.size()==1 && transfer.copy.front()==whole;
        if(entire) copy_context->CopyResource(staging.Get(),color_target.Get());
        else for(auto r:transfer.copy) {
            D3D11_BOX box{UINT(r.left),UINT(r.top),0,UINT(r.right),UINT(r.bottom),1};
            copy_context->CopySubresourceRegion(staging.Get(),0,UINT(r.left),UINT(r.top),0,
                                                color_target.Get(),0,&box);
        }
        auto dst=static_cast<std::uint8_t *>(upload_bits);
        const auto stride=std::size_t(w)*4;
        for(auto r:transfer.clear) {
            const std::size_t bytes=std::size_t(r.right-r.left)*4,offset=std::size_t(r.left)*4;
            for(int i=r.top;i<r.bottom;++i) std::memset(dst+std::size_t(i)*stride+offset,0,bytes);
        }
        if(!transfer.copy.empty()) {
            D3D11_MAPPED_SUBRESOURCE pixels{};
            check(copy_context->Map(staging.Get(),0,D3D11_MAP_READ,0,&pixels));
            auto src=static_cast<const std::uint8_t *>(pixels.pData);
            if(entire && pixels.RowPitch==stride) std::memcpy(dst,src,stride*h);
            else for(auto r:transfer.copy) {
                const std::size_t bytes=std::size_t(r.right-r.left)*4,offset=std::size_t(r.left)*4;
                for(int i=r.top;i<r.bottom;++i)
                    std::memcpy(dst+std::size_t(i)*stride+offset,src+std::size_t(i)*pixels.RowPitch+offset,bytes);
            }
            copy_context->Unmap(staging.Get(),0);
        }
        if(!transfer.dirty.empty() || !shown || opacity!=published_opacity) {
            POINT destination{x,y},source{};
            SIZE extent{w,h};
            BLENDFUNCTION blend{AC_SRC_OVER,0,opacity,AC_SRC_ALPHA};
            bool updated=false;
            if(shown && opacity==published_opacity && partial_upload && transfer.dirty.area()<whole.area()) {
                const auto d=transfer.dirty;
                RECT dirty{d.left,d.top,d.right,d.bottom};
                UPDATELAYEREDWINDOWINFO info{sizeof(info),nullptr,&destination,&extent,upload_dc,
                                            &source,0,&blend,ULW_ALPHA,&dirty};
                updated=UpdateLayeredWindowIndirect(window,&info)!=FALSE;
                if(!updated) partial_upload=false; // OS fallback uses the same exact alpha
            }
            if(!updated && !UpdateLayeredWindow(window,nullptr,&destination,&extent,upload_dc,&source,0,&blend,ULW_ALPHA))
                throw std::runtime_error("cannot publish click-through map bitmap: "+std::to_string(GetLastError()));
        }
        published_opacity=opacity;
        if(!shown) {
            if(!SetWindowPos(window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW))
                throw std::runtime_error("cannot show click-through map bitmap");
            shown=true;
        }
        std::swap(drawing_ink,painted_ink);
    }
    void window_title(const wchar_t *s) {
        if(last_title==s) return;
        if(SetWindowTextW(window,s)) last_title=s;
    }
    auto color(UINT rgb,float a=1.f) {brush->SetColor(ColorF(rgb,a));return brush.Get();}
    void text(std::wstring_view s,IDWriteTextFormat *font,D2D1_RECT_F box,UINT rgb=0xffffff) {
        dc->DrawText(s.data(),UINT32(s.size()),font,box,color(rgb),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void pill(D2D1_RECT_F rect,float radius,UINT tint,float alpha=1.f) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect,radius,radius),color(tint,alpha));
    }
    // 'unit' is one logical DIP in the caller's coordinate system. Big Map
    // draws in physical pixels; HUD layers already carry the scaling transform.
    // The returned rectangle includes both shadows and the exterior AA fringe.
    D2D1_RECT_F glass_panel(D2D1_RECT_F b,float radius,bool cool,float unit=1.f) {
        auto shifted=[&](float outset,float down) {
            return RectF(b.left-outset*unit,b.top+(down-outset)*unit,
                         b.right+outset*unit,b.bottom+(down+outset)*unit);
        };
        pill(shifted(5,6),radius+5*unit,0x04050a,.16f);
        pill(shifted(2,3),radius+2*unit,0x04050a,.36f);
        auto body=D2D1::RoundedRect(b,radius,radius);
        dc->FillRoundedRectangle(body,color(cool?0x101c29:0x16131d,.97f));
        auto tint=cool?glass_cool.Get():glass_warm.Get();
        tint->SetStartPoint(Point2F(b.left,b.top));tint->SetEndPoint(Point2F(b.left,b.bottom));
        dc->FillRoundedRectangle(body,tint);
        const UINT rim=cool?0x78c9d2:0xdfba72, light=cool?0xd3faff:0xfff1ce;
        dc->DrawRoundedRectangle(body,color(rim,.82f),1.25f*unit);
        const float ir=std::max(0.f,radius-2*unit);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(shifted(-2,0),ir,ir),color(light,.12f),unit);
        auto y=b.top+1.5f*unit;
        dc->DrawLine(Point2F(b.left+radius,y),Point2F(b.right-radius,y),
                     color(cool?0xb5f4ff:0xffe8b0,.35f),unit);
        return RectF(b.left-5*unit-1,b.top-unit-1,b.right+5*unit+1,b.bottom+11*unit+1);
    }
    void meter(float x,float y,float width,float height,int progress,int total,UINT tint) {
        pill(RectF(x,y,x+width,y+height),height*.5f,0xffffff,.16f);
        if(total>0 && progress>0) {
            float n=std::max(1.f,width*progress/total);
            pill(RectF(x,y,x+n,y+height),std::min(n,height)*.5f,tint);
        }
    }
    void calibrate(Device &dev,const wchar_t *label) {
        begin();
        dc->DrawRectangle(RectF(2,2,float(w-2),float(h-2)),color(0x61ff88),3);
        dc->FillRectangle(RectF(3,3,float(w-3),30),color(0x10212e,.88f));
        text(label,dev.normal.Get(),RectF(9,3,float(w-3),30));
        end();
    }
};
struct LocalTransform {
    ID2D1DeviceContext *dc;
    D2D1_MATRIX_3X2_F saved{};
    LocalTransform(Layer &l,float x,float y,float s,float side=1.f):dc(l.dc.Get()) {
        dc->GetTransform(&saved);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(s*side,s)*
                         D2D1::Matrix3x2F::Translation(x,y)*saved);
    }
    ~LocalTransform() {dc->SetTransform(saved);}
};
void horn(Device &dev,Layer &l,float x,float y,float scale,float side) {
    LocalTransform local(l,x,y,scale,side);
    l.dc->DrawGeometry(dev.seals.horn.Get(),l.color(0x271b27),2.2f);
    l.dc->FillGeometry(dev.seals.horn.Get(),l.crimson.Get());
    l.dc->DrawLine(Point2F(12,-8),Point2F(15,-4.4f),l.color(0x802529),1.7f);
    l.dc->DrawLine(Point2F(15,-10),Point2F(17.6f,-6.8f),l.color(0x802529),1.5f);
}
// An original geometric ox. Expressions use the existing device resources
// and change only at state transitions, not on every capture tick.
void ushi(Device &dev,Layer &l,float x,float y,float scale,UshiMood mood=UshiMood::happy) {
    LocalTransform local(l,x,y,scale);
    for(float side:{-1.f,1.f}) {
        horn(dev,l,0,0,1,side);
        l.dc->FillEllipse(D2D1::Ellipse(Point2F(14*side,1),5,3.7f),l.color(0xff8b70));
        l.dc->FillEllipse(D2D1::Ellipse(Point2F(15*side,1),2.9f,1.8f),l.color(0x882e39));
    }
    l.dc->DrawGeometry(dev.seals.face.Get(),l.color(0xffda99),1.7f);
    l.dc->FillGeometry(dev.seals.face.Get(),l.ember.Get());
    l.dc->FillGeometry(dev.seals.fringe.Get(),l.color(0xffebbb));
    l.dc->FillEllipse(D2D1::Ellipse(Point2F(0,8),9.6f,5.7f),l.color(0xffe3b1));
    for(float s:{-1.f,1.f}) {
        auto at=[&](float a,float b){return Point2F(s*a,b);};
        if(mood==UshiMood::celebrate) {
            LocalTransform eye(l,6*s,-.75f,1.f);
            l.dc->FillEllipse(D2D1::Ellipse(Point2F(0,0),4.45f,4.45f),l.color(0x37182c));
            l.dc->FillGeometry(dev.seals.star.Get(),l.color(0xffe672));
        } else if(mood==UshiMood::dozy) {
            float bend=1.75f;
            l.dc->DrawLine(at(3.3f,0),at(6,bend),l.color(0x331a28),1.9f);
            l.dc->DrawLine(at(6,bend),at(8.7f,0),l.color(0x331a28),1.9f);
        } else {
            float pupil=mood==UshiMood::teleport?3.2f:2.6f;
            l.dc->FillEllipse(D2D1::Ellipse(at(6,0),2.2f,pupil),l.color(0x2e1a29));
            l.dc->FillEllipse(D2D1::Ellipse(at(5.6f,-1),.92f,.92f),l.color(0xfff8ec));
            l.dc->DrawLine(at(3.5f,-3.8f),at(8.2f,-5.f),l.color(0x401f2b),1.45f);
        }
        l.dc->FillEllipse(D2D1::Ellipse(at(10.1f,3),2.8f,1.1f),l.color(0xffb081));
        l.dc->FillEllipse(D2D1::Ellipse(at(3.8f,7.4f),1.5f,1.8f),l.color(0x472134));
    }
    auto stroke=[&](float a,float b,float c,float d,UINT color,float w=1.6f) {
        l.dc->DrawLine(Point2F(a,b),Point2F(c,d),l.color(color),w);
    };
    if(mood==UshiMood::teleport) {
        l.dc->DrawEllipse(D2D1::Ellipse(Point2F(0,16),19,4),l.color(0x7bf8fa),1.6f);
        for(float s:{-1.f,1.f}) {
            stroke(18*s,10,21*s,6,0xc1fffe);
            stroke(21*s,6,24*s,10,0xc1fffe);
        }
    } else if(mood==UshiMood::dozy) {
        stroke(15,-5,22,-5,0xcce7ff);
        stroke(22,-5,15,2,0xcce7ff);
        stroke(15,2,22,2,0xcce7ff);
    } else if(mood==UshiMood::celebrate) {
        for(float s:{-1.f,1.f}) {
            stroke(19*s,5,19*s,14,0xffd974,2);
            stroke(15*s,9.5f,23*s,9.5f,0xfff2b2,2);
        }
        l.dc->FillEllipse(D2D1::Ellipse(Point2F(0,11),2.6f,2.1f),l.color(0x76243d));
    } else {
        stroke(-2.5f,10,0,11.5f,0x76243d);
        stroke(0,11.5f,2.5f,10,0x76243d);
    }
}
void beetle(Device &dev,Layer &l,float x,float y,float scale,UINT tint) {
    LocalTransform local(l,x,y,scale);
    l.dc->FillGeometry(dev.seals.beetle.Get(),l.color(tint));
    l.dc->DrawLine(Point2F(-6,-1),Point2F(6,-1),l.color(0x382336),1.5f);
    l.dc->DrawLine(Point2F(0,-1),Point2F(0,9),l.color(0x382336),1.3f);
    l.dc->FillEllipse(D2D1::Ellipse(Point2F(-3.5f,2),1.5f,1.5f),l.color(0xffffff,.7f));
}
void category(Layer &l,D2D1_POINT_2F p,Kind kind,float alpha,float r) {
    auto tint=hud::tone(kind);
    auto at=[&](float x,float y){return Point2F(p.x+x*r,p.y+y*r);};
    auto line=[&](float a,float b,float c,float d,float width=1.5f) {
        l.dc->DrawLine(at(a,b),at(c,d),l.color(tint,alpha),width);
    };
    auto ring=[&](float x,float y,float radius){
        l.dc->DrawEllipse(D2D1::Ellipse(at(x,y),r*radius,r*radius),l.color(tint,alpha),1.5f);
    };
    l.dc->FillEllipse(D2D1::Ellipse(p,r+2,r+2),l.color(0x13141c,alpha));
    switch(kind) {
    case Kind::chest:
        l.dc->FillRoundedRectangle(D2D1::RoundedRect(RectF(p.x-r,p.y-.76f*r,p.x+r,p.y+.76f*r),1,1),
                                   l.color(tint,alpha));
        l.dc->DrawLine(at(-1,-.14f),at(1,-.14f),l.color(paint::ink,alpha),1.3f);
        l.dc->DrawLine(at(0,-.14f),at(0,.4f),l.color(paint::ink,alpha),1.8f);break;
    case Kind::oculus:
        for(float side:{-1.f,1.f}) {line(0,-1,.82f*side,0);line(.82f*side,0,0,1);}
        l.dc->FillEllipse(D2D1::Ellipse(p,1,1),l.color(tint,alpha));break;
    case Kind::investigate: ring(-.2f,-.2f,.60f);line(.23f,.23f,.9f,.9f,2.f);break;
    case Kind::wingdrop:
        for(float side:{-1.f,1.f}) {line(0,.8f,side,-.85f,1.8f);line(0,.8f,side,.1f,1.5f);}break;
    case Kind::button: ring(0,0,.85f);line(-.4f,0,-.13f,0);line(.13f,0,.4f,0);break;
    case Kind::blueprint:
        l.dc->DrawRectangle(RectF(p.x-r*.7f,p.y-r*.9f,p.x+r*.7f,p.y+r*.9f),l.color(tint,alpha),1.3f);
        line(-.4f,-.28f,.4f,-.28f,1);line(-.4f,.3f,.05f,.3f,1);break;
    case Kind::mora: ring(0,0,.85f);ring(0,0,.23f);break;
    case Kind::spincrystal:
        line(0,-1,0,1);line(-1,0,1,0);line(-.55f,-.55f,.55f,.55f);line(.55f,-.55f,-.55f,.55f);break;
    default: ring(0,0,.68f);break;
    }
}
bool decode(Device &dev,ID2D1DeviceContext *dc,const std::vector<std::uint8_t> &bytes,ComPtr<ID2D1Bitmap1> &dst) {
    if(!dev.wic || bytes.empty() || bytes.size()>512*1024) return false;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT w=0,h=0;
    if(FAILED(dev.wic->CreateStream(&stream)) ||
       FAILED(stream->InitializeFromMemory(const_cast<BYTE *>(bytes.data()),DWORD(bytes.size()))) ||
       FAILED(dev.wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder)) ||
       FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&w,&h)) ||
       !w || !h || w>1920 || h>1080 || FAILED(dev.wic->CreateFormatConverter(&converter)) ||
       FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,
             nullptr,0.,WICBitmapPaletteTypeCustom))) return false;
    return SUCCEEDED(dc->CreateBitmapFromWicBitmap(converter.Get(),nullptr,dst.ReleaseAndGetAddressOf()));
}
// Only fixed installation-relative artwork. Hold ancestor directory handles
// (without FILE_SHARE_DELETE) while opening the file itself, reject device/
// UNC paths, network drives and every reparse point. Check bounds on the
// actual opened handle, not a previous filesystem lookup.
static std::vector<std::uint8_t> locked_art_bytes(const wchar_t* subdir,const wchar_t* name,std::size_t limit) {
    std::array<wchar_t,32768> path{};
    auto n=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
    if(n<3 || n>=path.size() || path[1]!=L':' || path[2]!=L'\\') return {};
    std::filesystem::path exe(path.data());
    auto root=exe.root_path();auto drive=GetDriveTypeW(root.c_str());
    if(drive!=DRIVE_FIXED && drive!=DRIVE_REMOVABLE && drive!=DRIVE_RAMDISK && drive!=DRIVE_CDROM) return {};
    using H=std::unique_ptr<void,decltype(&CloseHandle)>;
    // OPEN_REPARSE_POINT prevents traversal of the last component. Opening
    // every component relative to the already-locked absolute chain prevents
    // redirection via assets/itto or a parent junction.
    std::vector<H> parents;
    auto cur=root;
    auto rel=exe.parent_path().relative_path()/L"assets"/subdir;
    auto safe=[&](HANDLE h,bool dir) {
        BY_HANDLE_FILE_INFORMATION info{};
        return h!=INVALID_HANDLE_VALUE && GetFileType(h)==FILE_TYPE_DISK && GetFileInformationByHandle(h,&info) &&
            !(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) && bool(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)==dir;
    };
    for(const auto &component:rel) {
        if(component==L".." || component==L"." || parents.size()>=64) return {};
        cur/=component;
        auto raw=CreateFileW(cur.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
        if(raw==INVALID_HANDLE_VALUE) return {};
        parents.emplace_back(raw,CloseHandle);if(!safe(raw,true)) return {};
    }
    auto filename=cur/name;
    auto raw=CreateFileW(filename.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(raw==INVALID_HANDLE_VALUE) return {};
    H h(raw,CloseHandle);LARGE_INTEGER sz{};
    if(!safe(raw,false) || !GetFileSizeEx(raw,&sz) || sz.QuadPart<33 || std::uint64_t(sz.QuadPart)>limit) return {};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(sz.QuadPart));DWORD got{};
    if(!ReadFile(raw,bytes.data(),DWORD(bytes.size()),&got,nullptr) || got!=bytes.size()) return {};
    return bytes;
}
std::vector<std::uint8_t> sprite_bytes(Sprite slot) {
    static constexpr const wchar_t *names[]={L"ushi_happy_hud.png",L"ushi_sleepy_hud.png",L"ushi_celebrate_hud.png",
                                              L"onikabuto_hud.png",L"itto_hero_hud.png"};
    auto bytes=locked_art_bytes(L"itto",names[unsigned(slot)],256*1024);
    if(bytes.size()<33) return {};
    constexpr unsigned char png[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82};
    auto dim=[&](unsigned off) {return (UINT(bytes[off])<<24)|(UINT(bytes[off+1])<<16)|(UINT(bytes[off+2])<<8)|bytes[off+3];};
    const unsigned edge=slot==Sprite::hero?160:slot==Sprite::beetle?96:128;
    if(std::memcmp(bytes.data(),png,sizeof(png)) || dim(16)!=edge || dim(20)!=edge || bytes[24]!=8 || bytes[25]!=6) return {};
    return bytes;
}
// Prewarm once outside BeginDraw. A temporary context allocates shareable
// bitmaps on the same D2D device as compass and board; resize keeps them,
// device loss invalidates/rebuilds them. Minimal theme never loads artwork.
void prepare_sprites(Device &dev) noexcept {
    if(dev.sprites_ready) return;
    dev.sprites_ready=true;
    ComPtr<ID2D1DeviceContext> dc;
    if(!dev.wic || FAILED(dev.d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc))) return;
    for(unsigned i=0;i<dev.sprites.size();++i) {
        try {auto bytes=sprite_bytes(Sprite(i));decode(dev,dc.Get(),bytes,dev.sprites[i]);}
        catch(...) {dev.sprites[i].Reset();}
    }
}
using hud::MapIcon;
std::vector<std::uint8_t> map_icon_bytes(MapIcon icon) {
    const auto slot=unsigned(icon);
    if(slot>=hud::map_icon_files.size()) return {};
    auto bytes=locked_art_bytes(L"map_icons",hud::map_icon_files[slot],hud::map_icon_limit);
    if(!hud::map_icon_png(bytes)) return {};
    return bytes;
}
void prepare_map_icons(Device &dev) noexcept {
    if(dev.map_icons_ready) return;
    dev.map_icons_ready=true; // negative caching too; retry only on a new D2D device
    ComPtr<ID2D1DeviceContext> dc;
    if(!dev.wic || FAILED(dev.d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc))) return;
    for(std::size_t i=0;i<dev.map_icons.size();++i) try {
        const auto bytes=map_icon_bytes(MapIcon(i));
        if(!bytes.empty()) decode(dev,dc.Get(),bytes,dev.map_icons[i]);
    } catch(...) {dev.map_icons[i].Reset();}
}
// No IO, decode, or GPU allocations in this path. An unknown kind is not a chest.
void map_icon(Device &dev,Layer &l,D2D1_POINT_2F p,Kind kind,float edge,float alpha=1.f,bool teleport=false) {
    const unsigned i=unsigned(hud::map_icon_slot(kind,teleport));const float h=edge*.5f;
    if(i<dev.map_icons.size() && dev.map_icons[i]) {
        auto box=RectF(p.x-h,p.y-h,p.x+h,p.y+h);
        l.dc->DrawBitmap(dev.map_icons[i].Get(),&box,alpha,D2D1_INTERPOLATION_MODE_LINEAR,nullptr,nullptr);
    } else if(teleport) {
        const float r=h*.80f;
        auto pen=l.color(0x6befff,alpha);
        for(float side:{-1.f,1.f}) {
            const auto wing=Point2F(p.x+side*r*.75f,p.y);
            l.dc->DrawLine(Point2F(p.x,p.y-r),wing,pen,1.4f);
            l.dc->DrawLine(wing,Point2F(p.x,p.y+r),pen,1.4f);
        }
        l.dc->FillEllipse(D2D1::Ellipse(p,r*.22f,r*.22f),pen);
    } else category(l,p,kind,alpha,h*.76f);
}
// Center and radius are in the same units as the caller's current transform.
// Big Map uses identity (physical client pixels). Cards/ledger use logical DIPs.
hud::PinInk draw_map_pin(Device &dev,Layer &l,D2D1_POINT_2F p,Kind kind,hud::PinRole role,
                         float radius,int state=0,bool hot=false,float phase=0,bool free_nav=false,bool teal=false,int sublayer_tag=0,int sequence=0) {
    using R=hud::PinRole;
    auto m=hud::pin_ink(role,radius,state,hot,phase);
    auto ring=[&](float r,UINT color,float alpha,float width) {
        l.dc->DrawEllipse(D2D1::Ellipse(p,r,r),l.color(color,alpha),width);
    };
    auto base=role==R::teleport?0x0f2736:role==R::official?0x141b26:role==R::other?0x161d28:
              role==R::focus?0x181522:0x1b1824;
    auto rim=role==R::teleport?0x6befff:role==R::official?0xc6d8e8:role==R::other?0x9db8cc:
             teal?0x75f4dc:role==R::focus?0xf6d386:0xe6c073;
    const float fill_a=(role==R::other?.86f:role==R::official?.80f:role==R::route?.93f:1.f);
    auto shadow=[&](float dy,float r,float a) {
        l.dc->FillEllipse(D2D1::Ellipse(Point2F(p.x,p.y+dy),r,r),l.color(0x05070d,a*m.art_alpha));
    };
    shadow(2.2f,m.shadow_far_r,.24f);
    shadow(1.4f,m.shadow_near_r,.44f);
    const UINT pulse=free_nav?0x47edda:teal?0x75f4dc:0xffd57a;
    if(m.halo_r) {
        ring(m.outer_halo_r,pulse,.26f*m.art_alpha,1.2f);
        ring(m.halo_r,pulse,(.92f-.24f*phase)*m.art_alpha,2.f);
        LocalTransform tip(l,p.x,p.y+m.r,1.f);
        l.dc->DrawGeometry(dev.seals.pin_tip.Get(),l.color(0x0d0b14,.95f*m.art_alpha),1.5f);
        l.dc->FillGeometry(dev.seals.pin_tip.Get(),l.color(pulse,m.art_alpha));
    }
    ring(m.r+.9f,0x0d0b14,.85f*m.art_alpha,1.2f);
    l.dc->FillEllipse(D2D1::Ellipse(p,m.r,m.r),l.color(base,fill_a*m.art_alpha));
    ring(m.r,rim,(role==R::official?.76f:1.f)*m.art_alpha,m.stroke);
    ring(m.r-1.5f,0xfff5dc,.20f*m.art_alpha,.9f);
    map_icon(dev,l,p,kind,m.r*1.56f,m.art_alpha,role==R::teleport);
    if(m.skip_r) ring(m.skip_r,0xff9b7a,1,1.7f);
    if(m.hover_r) ring(m.hover_r,0xffe7a6,1,2.4f);
    if(m.badge_r) {
        auto c=Point2F(p.x+m.badge_xy,p.y+m.badge_xy);const float b=m.badge_r;
        auto disc=D2D1::Ellipse(c,b,b);
        l.dc->FillEllipse(disc,l.color(0x163d30));
        l.dc->DrawEllipse(disc,l.color(0x8ff5b8),1.3f);
        auto mark=l.color(0xc2ffcf);
        l.dc->DrawLine(Point2F(c.x-.58f*b,c.y),Point2F(c.x-.15f*b,c.y+.36f*b),mark,1.45f);
        l.dc->DrawLine(Point2F(c.x-.15f*b,c.y+.36f*b),Point2F(c.x+.58f*b,c.y-.40f*b),mark,1.45f);
    }
    // Decorative medallion stamps never create hit regions of their own.
    auto stamp=[&](const std::wstring &label,bool right) {
        const auto g=hud::corner_stamp(m.r,right,int(label.size()));
        const auto c=Point2F(p.x+g.dx,p.y+g.dy);
        const auto circle=D2D1::Ellipse(c,g.r,g.r);
        l.dc->FillEllipse(circle,l.color(right?0x2d1f4d:0x32271f,.97f));
        l.dc->DrawEllipse(circle,l.color(right?0xc49bff:0xe6c37a),1.f);
        const float half=right?5.1f:2.98f*float(label.size());
        l.text(label,dev.badge.Get(),RectF(c.x-half,c.y-g.r,c.x+g.r,c.y+g.r),right?0xf2eaff:0xffe8af);
        m.ink_radius=std::max(m.ink_radius,g.damage_radius());
    };
    if(sublayer_tag==1 || sublayer_tag==2)stamp(sublayer_tag==2?L"影":L"下",true);
    if(sequence>0)stamp(std::to_wstring(sequence),false);
    return m;
}
bool sticker(Device &dev,Layer &l,Sprite s,float x,float y,float edge) noexcept {
    const auto i=unsigned(s);
    if(!dev.sprites[i]) return false;
    float r=edge*.5f;auto box=RectF(x-r,y-r,x+r,y+r);
    l.dc->DrawBitmap(dev.sprites[i].Get(),&box,1.f,D2D1_INTERPOLATION_MODE_LINEAR,nullptr,nullptr);
    return true;
}
void portrait(Device &d,Layer &l,float x,float y,float size,UshiMood mood,float fallback_scale) {
    auto art=mood==UshiMood::celebrate?Sprite::celebrate:mood==UshiMood::dozy?Sprite::sleepy:Sprite::happy;
    if(!sticker(d,l,art,x,y,size)) ushi(d,l,x,y,fallback_scale,mood);
}
} // namespace

// Standalone sampling-box preview. No map, route or capture pipeline is opened.
struct RoiPreview::Impl {
    Device dev;
    std::array<Layer,3> layers;
    void clear() {
        for(auto &l:layers) l.reset();
        dev=Device{};
    }
    void hide() {for(auto &l:layers) l.hide();}
    bool show(HWND game,Layout layout) {
        POINT origin{};
        if(!ClientToScreen(game,&origin)) {hide();return false;}
        auto mon=MonitorFromWindow(game,MONITOR_DEFAULTTONEAREST);
        if(dev.display!=mon || !dev.d3d || FAILED(dev.d3d->GetDeviceRemovedReason())) {
            clear();dev.init(mon);
        }
        const std::array<Rect,3> boxes{layout.map,layout.prompt,layout.loot};
        static constexpr const wchar_t *names[]{L"小地图",L"交互提示",L"拾取提示"};
        for(std::size_t i=0;i<boxes.size();++i) {
            const auto &b=boxes[i];
            auto &l=layers[i];
            if(l.place(dev,origin.x+b.x,origin.y+b.y,b.w,b.h)) {
                l.calibrate(dev,names[i]);
            }
        }
        return true;
    }
};
RoiPreview::RoiPreview():impl_(std::make_unique<Impl>()){}
RoiPreview::~RoiPreview()=default;
void RoiPreview::hide(){impl_->hide();}
bool RoiPreview::show(HWND game,Layout layout){return impl_->show(game,layout);}

struct Overlay::Impl {
    const Route &route;
    Device dev;
    // High-rate visuals are disabled, no-activate DComp HWNDs. Compact
    // layered chrome and the explicitly shaped input proxy remain separate.
    Layer path{false},compass{true},card{true},board{true},world{false};
    WorldPinMotion pin_motion{};
    bool pins_ready{};
    // Input lives on a distinct shaped HWND: HTTRANSPARENT alone does not
    // guarantee cross-process pass-through for nonzero-alpha decorative pixels.
    struct HitBox {float l,t,r,b;HudAction action;bool operator==(const HitBox&) const=default;};
    Layer input{true};
    std::vector<HitBox> boxes;
    std::vector<AlphaRect> passive_map,active_masks;
    std::vector<RenderedRoutePin> pins,drawn_pins,visible_pins;
    std::vector<ButtonRect> strip_ui,side_ui,board_ui,world_ui;
    HudAction hover{};
    std::optional<SelectedPin> selected;
    bool drawer_collapsed{},external_drag{};
    ULONGLONG drawer_motion_start{};
    int hit_radius{11};
    using Press=PinPress;
    struct ClickStamp {
        HudAction a{}; Press button{}; std::uint64_t generation{}; int x{},y{};
        HudClick click{};
    };
    std::optional<ClickStamp> down,up;
    std::uint64_t generation{};
    int client_width{},client_height{};
    int game_x{},game_y{};
    bool alive{},release_region{};
    OverlayDiag diag{};
    mutable std::optional<ULONGLONG> released_at;
    bool finishing() const {
        if(last.world.valid() || !(down || up)){released_at.reset();return false;}
        if(GetAsyncKeyState(VK_MENU)&0x8000){released_at.reset();return false;}
        const auto now=GetTickCount64();
        if(!released_at) released_at=now; // first observed key-up, not last 16/65ms poll
        return release_grace(true,*released_at,now);
    }
    void off() {
        if(input.shown) {input.hide();input.set_interactive(false);}
        alive=false;release_region=false;released_at.reset();if(down || up) ++diag.drop;down.reset();up.reset();hover={};boxes.clear();pins.clear();++generation;
    }
    bool eligible(bool release=false) const {
        // Foreground/Alt can change between render timer and button-up.
        if(!alive || !last.game || GetForegroundWindow()!=last.game || !IsWindowVisible(last.game) ||
           IsIconic(last.game) || last.calibrating) return false;
        POINT p{};RECT r{};
        if(!ClientToScreen(last.game,&p) || !GetClientRect(last.game,&r) || p.x!=game_x || p.y!=game_y ||
           r.right!=client_width || r.bottom!=client_height) return false;
        return !(GetAsyncKeyState(VK_ESCAPE)&0x8000) && (last.overview || last.world.valid() ||
            (last.edit_mode && (last.pinned || (GetAsyncKeyState(VK_MENU)&0x8000) || (release && finishing()))));
    }
    HudAction hit(int x,int y,Press button,bool release=false) const {
        if(!eligible(release) || x<0 || y<0 || x>=client_width || y>=client_height) return {};
        if(!last.overview && !last.world.valid()) {
            const auto m=last.layout.map;
            if(x>=m.x && y>=m.y && x<m.x+m.w && y<m.y+m.h) return {};
        }
        for(auto it=boxes.rbegin();it!=boxes.rend();++it)
            if(x>=it->l && x<it->r && y>=it->t && y<it->b) return button==Press::hover || button==Press::left || button==Press::alt_left?it->action:HudAction{};
        for(auto &r:active_masks) if(x>=r.left && y>=r.top && x<r.right && y<r.bottom) return {};
        if(pins_ready && !external_drag && last.world.contains(x,y)) {
            auto intent=pin_intent(button);if(intent==PinIntent::ignore)return {};
            auto a=hit_route_pin(pins,float(x),float(y),intent==PinIntent::navigate,hit_radius);
            if(a.kind!=HudActionKind::none && intent==PinIntent::inspect) a.kind=HudActionKind::inspect_pin;
            return a;
        }
        return {};
    }
    std::optional<HudClick> identity(HudAction a) const {
        if(!last.session || a.kind==HudActionKind::none) return {};
        auto &s=*last.session;
        if(s.revision()!=last.revision) return {};
        int part=s.current(),i=s.navigation().index();
        if((a.kind==HudActionKind::inspect_pin && a.official_id.empty()) || a.kind==HudActionKind::select_part || a.kind==HudActionKind::open_video_timestamp || a.kind==HudActionKind::jump_item || a.kind==HudActionKind::toggle_item_done) {
            part=a.part;i=a.index;
        }
        if(!s.at(part)) return {};
        auto &p=s.series().parts[part];
        if(!p.route || p.progress_key.empty() || i < -1 || i>=int(p.route->points.size())) return {};
        HudClick c{a,last.revision,part,i,i<0?-1:s.at(part)->state(i),p.progress_key};
        if((a.kind==HudActionKind::inspect_pin && !a.official_id.empty()) || a.kind==HudActionKind::toggle_official_pin_done || a.kind==HudActionKind::nav_official) {
            if(!last.world.valid() || !last.show_official_pins || a.official_id.empty()) return {};
            c.official_map=s.series().verified_map_sha256;c.official_pin=a.official_id;
            c.official_old=s.official_state(c.official_pin);
        }
        if(!last.overview && pin_action(a.kind)) {
            auto pin=std::find_if(visible_pins.begin(),visible_pins.end(),[&](const auto &p){
                return p.part==a.part && p.index==a.index && p.official_id==a.official_id;
            });
            if(pin==visible_pins.end() || !pins_ready || external_drag) return {};
            c.world_epoch=last.measured_world.epoch;
            c.projected=true;c.pin_x=pin->x;c.pin_y=pin->y;
        }
        return c;
    }
    static LRESULT CALLBACK input_proc(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
        if(msg==WM_NCCREATE) {
            auto cs=reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        auto self=reinterpret_cast<Impl*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(msg==WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if(!self) return DefWindowProcW(h,msg,wp,lp);
        if(msg==WM_MOUSEMOVE && (wp&MK_LBUTTON) && !self->down && self->last.world.valid()) {
            // An orphaned move can arrive before the next 16 ms paint timer.
            // Drop the shaped HWND immediately; never forward or synthesize input.
            self->external_drag=true;self->off();return 0;
        }
        if(msg==WM_NCHITTEST) {
            if(self->external_drag && !(GetAsyncKeyState(VK_LBUTTON)&0x8000))self->external_drag=false;
            POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if(!ScreenToClient(h,&p)) return HTTRANSPARENT;
            auto under=self->hit(p.x,p.y,Press::hover);
            if(self->external_drag) return HTTRANSPARENT;
            if(!self->down && (GetAsyncKeyState(VK_LBUTTON)&0x8000)) {
                GUITHREADINFO g{sizeof(g)};
                if(GetGUIThreadInfo(GetWindowThreadProcessId(self->last.game,nullptr),&g) &&
                   g.hwndCapture && g.hwndCapture!=h) return HTTRANSPARENT;
            }
            if(under.kind!=HudActionKind::none) return HTCLIENT;
            return self->down && self->finishing() && self->hit(p.x,p.y,self->down->button,true)==self->down->a ?
                HTCLIENT:HTTRANSPARENT;
        }
        if(msg==WM_CANCELMODE || msg==WM_CAPTURECHANGED) {self->down.reset();return 0;}
        if(msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN || msg==WM_MBUTTONDOWN ||
           msg==WM_LBUTTONUP || msg==WM_RBUTTONUP || msg==WM_MBUTTONUP) {
            int x=GET_X_LPARAM(lp),y=GET_Y_LPARAM(lp);
            const bool press_down=msg==WM_LBUTTONDOWN || msg==WM_RBUTTONDOWN || msg==WM_MBUTTONDOWN;
            const bool left=msg==WM_LBUTTONDOWN || msg==WM_LBUTTONUP;
            const auto button=left?(!press_down && self->down && self->down->button==Press::alt_left?Press::alt_left:
                ((GetAsyncKeyState(VK_MENU)&0x8000)?Press::alt_left:Press::left)):
                (msg==WM_RBUTTONDOWN || msg==WM_RBUTTONUP)?Press::right:Press::middle;
            HudAction a=self->hit(x,y,button,!press_down);
            if(press_down) {
                self->down.reset();self->up.reset();
                if(auto c=self->identity(a)) {
                    self->released_at.reset();self->down=ClickStamp{a,button,self->generation,x,y,*c};
                }
            } else {
                auto press=std::exchange(self->down,std::nullopt);
                if(press && press->a==a && press->button==button && press->generation==self->generation &&
                   (!press->click.projected || pin_drift_ok(press->x,press->y,x,y))) {
                    press->x=x;press->y=y;self->up=std::move(press);
                } else if(press) ++self->diag.drop;
                if(!self->last.world.valid() && !self->last.overview && !self->last.pinned && !(GetAsyncKeyState(VK_MENU)&0x8000)) {
                    // The last up is queued for identity validation, but must
                    // not consume another click between this message and the timer.
                    self->input.set_interactive(false);self->release_region=true;
                }
            }
            return 0;
        }
        if(msg==WM_SETCURSOR) {SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE;}
        return DefWindowProcW(h,msg,wp,lp);
    }
    bool create_input() {
        if(!input.window) {
            WNDCLASSW wc{};wc.lpfnWndProc=input_proc;wc.lpszClassName=L"TeyvatGuide.ScopedControls.R9";
            wc.hInstance=GetModuleHandleW(nullptr);wc.hbrBackground=(HBRUSH)GetStockObject(BLACK_BRUSH);
            if(!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
            input.window=CreateWindowExW(WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_TRANSPARENT,
                wc.lpszClassName,L"TeyvatGuide · controls",WS_POPUP,0,0,1,1,nullptr,nullptr,wc.hInstance,this);
            if(!input.window) return false;
            if(!SetLayeredWindowAttributes(input.window,0,1,LWA_ALPHA)) {input.reset();return false;}
        }
        return input.apply_affinity(true,!input.shown); // never share the input proxy
    }
    HudControls controls(const View &v) const {
        auto &s=*v.session; HudControls c;
        c.chain=v.show_part_chain;c.capture=v.capture_preference;c.can_capture=!v.demo && v.capture_eligible;
        c.filter=v.marker_filter;c.mode=v.mode;c.official=v.show_official_pins;c.other=v.show_other_parts_markers;
        c.pinned=v.pinned;c.navigation_mode=v.navigation_mode;c.free=v.custom!=nullptr;c.can_nearest=v.can_nearest;
        c.hide_completed=v.hide_completed;c.sound_cue=v.sound_cue;c.can_mark=v.current>=0 || v.custom;
        c.can_undo=v.undo && (s.undo_is_official() || s.undo_part()==s.current());
        c.can_prev=c.can_next=s.navigation().remaining()>0;c.can_part=s.next_unfinished()>=0;c.can_auto=v.can_auto;
        return c;
    }
    void chip(Layer &l,const ButtonRect &b,Kind icon_kind=Kind::other,bool show_icon=false,bool primary=false,bool secondary=false) {
        const bool over=b.enabled && hover==b.action,teal=ink_theme==Theme::minimal;
        if(b.show_icon && !show_icon) {icon_kind=b.icon_kind;show_icon=true;}
        primary=primary || b.primary;
        const bool active=b.active && b.enabled;
        const UINT fill=!b.enabled?0x23212b:primary?(teal?(over?0x24665d:0x1e534d):(over?0x8a2f38:0x6b252d)):
                        over?(teal?0x203c40:0x3c302b):active || secondary?(teal?0x20403e:0x493824):(teal?0x101e2b:0x1f1c2a);
        const UINT rim=!b.enabled?0x383543:teal?(active || primary || secondary || over?0x75f4dc:0x40575e):
                       primary?0xf3c872:over?0xf4d07e:active || secondary?0xecc268:0x5a5068;
        const UINT fg=!b.enabled?0x7b7685:primary?0xfff7ea:teal?0xd7fff6:over?0xfff1c4:active || secondary?0xffe59e:0xf5efe6;
        const float sw=!b.enabled?1.1f:primary?1.5f:over?1.4f:active || secondary?1.5f:1.1f;
        const auto box=D2D1::RoundedRect(RectF(b.x+sw/2,b.y+sw/2,b.x+b.w-sw/2,b.y+b.h-sw/2),7,7);
        l.dc->FillRoundedRectangle(box,l.color(fill,!b.enabled?.78f:over?.98f:active||primary?.97f:.95f));
        l.dc->PushAxisAlignedClip(RectF(b.x,b.y,b.x+b.w,b.y+b.h*.45f),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        l.dc->FillRoundedRectangle(box,l.color(0xffffff,(over || primary)?.11f:.06f));
        l.dc->PopAxisAlignedClip();
        l.dc->DrawRoundedRectangle(box,l.color(rim),sw);
        if(b.w>14 && b.h>8)
            l.dc->DrawLine(Point2F(b.x+7,b.y+b.h-2.5f),Point2F(b.x+b.w-7,b.y+b.h-2.5f),
                           l.color(0x05070d,.32f),1.f);
        using A=HudActionKind;
        const auto a=b.action.kind;
        const bool layer_switch=a==A::toggle_official_pins || a==A::toggle_other_parts ||
                                a==A::toggle_hide_completed || a==A::pin_passthrough || a==A::toggle_part_chain || a==A::toggle_allow_capture;
        float x=b.x+4,right=b.x+b.w-4;const float cy=b.y+b.h*.5f;
        if(show_icon) {
            const float edge=std::min(18.f,b.h*.68f);
            map_icon(dev,l,Point2F(b.x+10+edge*.5f,cy),icon_kind,edge,b.enabled?1.f:.4f);
            x=b.x+10+edge+6;
        }
        if(layer_switch) {
            const auto lamp=D2D1::Ellipse(Point2F(b.x+11,cy),3,3);
            if(active) {
                l.dc->FillEllipse(D2D1::Ellipse(lamp.point,4.6f,4.6f),l.color(rim,.20f));
                l.dc->FillEllipse(lamp,l.color(rim));
            } else l.dc->DrawEllipse(lamp,l.color(0x8b8495),1.1f);
            x=b.x+19;
        } else if(active) {
            l.dc->FillEllipse(D2D1::Ellipse(Point2F(b.x+b.w-8,cy),2.f,2.f),l.color(rim));
            right-=7;
            if(!show_icon)x+=7;
        }
        l.text(b.label,primary?dev.center_label.Get():dev.center_small.Get(),RectF(x,b.y,right,b.y+b.h),fg);
    }
    void sync_input(const View &v,bool context_change) {
        if((!v.edit_mode && !v.world.valid() && !v.overview) || v.calibrating || (v.overview?!board.shown:
           v.world.valid()?!world.shown:(!compass.shown && !card.shown))) {off();return;}
        POINT pos{};RECT rc{};
        if(!ClientToScreen(v.game,&pos) || !GetClientRect(v.game,&rc) || rc.right<1 || rc.bottom<1 || !create_input()) {off();return;}
        std::vector<HitBox> next;
        auto push=[&](const Layer &l,const auto &buttons,float sx,float sy) {
            for(auto &b:buttons) if(b.enabled) {
                int dx=l.x-pos.x,dy=l.y-pos.y;
                auto clip=clipped_button(b,sx,sy,dx,dy,l.w,l.h,rc.right,rc.bottom);
                if(clip.visible()) next.push_back({clip.l,clip.t,clip.r,clip.b,b.action});
            }
        };
        static const std::vector<RenderedRoutePin> empty;
        // A physical down delivered to this HWND owns its matched release. A down
        // elsewhere belongs to the game until release, even across our chrome.
        // Never remove an owned left press from the grid mid-click.
        const bool held=(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0;
        if(!held) external_drag=false;
        else if(v.world.valid() && !down && !up) external_drag=true;
        const bool plain_drag=held && external_drag;
        const int radius=pin_hit_radius(GetDpiForWindow(v.game)/96.f);
        auto &markers=pins_ready && !v.overview && !plain_drag?drawn_pins:empty;
        if(v.overview) push(board,board_ui,board.w/1060.f,board.h/774.f);
        else if(v.world.valid()) {if(!plain_drag)push(world,world_ui,1,1);}
        else {
            if(compass.shown) push(compass,strip_ui,compass.w/704.f,compass.h/80.f);
            const float scale=hud::stack_transform(card.w,card.h,hud::stack_desired(v.edit_mode,v.alt_held));
            if(card.shown) push(card,side_ui,scale,scale);
        }
        const bool release_only=!v.world.valid() && !v.overview && !v.pinned && !v.alt_held;
        bool changed=!alive || hit_radius!=radius || release_only!=release_region || context_change || game_x!=pos.x || game_y!=pos.y ||
            client_width!=rc.right || client_height!=rc.bottom || next!=boxes ||
            markers!=pins;
        static const std::vector<AlphaRect> no_masks;
        const auto &mask=!markers.empty()?passive_map:no_masks;
        changed=changed || mask!=active_masks;
        if(!changed) return;
        // Replacing screen-space regions is not an input mode change. Preserve
        // the down identity through ordinary frame updates; fail closed on errors.
        if(context_change || game_x!=pos.x || game_y!=pos.y || client_width!=rc.right || client_height!=rc.bottom) off();
        struct Update {Impl *self;bool ok{};~Update(){if(!ok) self->off();}} update{this};
        // Never create a full-client catcher. Win32 transfers ownership of the
        // region on success; outside it mouse events reach the real game.
        // Build the union in CPU memory, then upload ONE region. Calling
        // CombineRgn thousands of times on every pan would penalize dense maps.
        std::vector<RECT> runs;
        runs.reserve(next.size()*50+markers.size()*29);
        auto row=[&](int y,int x,int end) {
            if(end>x && y>=0 && y<rc.bottom)
                runs.push_back(RECT{std::max(0,x),y,std::min(int(rc.right),end),y+1});
        };
        for(auto &b:next) for(int y=std::max(0,int(std::ceil(b.t)));y<std::min(int(rc.bottom),int(std::ceil(b.b)));++y)
            row(y,int(std::ceil(b.l)),int(std::ceil(b.r)));
        for(auto &m:markers) {
            for(int y=std::max(0,int(std::ceil(m.y-radius)));y<=m.y+radius && y<rc.bottom;++y) {
                auto [left,right]=pin_disk_row(m.x,m.y,y,radius);
                int l=std::max(0,left),r=std::min(int(rc.right),right);
                while(l<r) {
                    int cell=int(std::int64_t(l)*WorldView::cols/rc.right);
                    int end=std::min(r,int(((cell+1)*std::int64_t(rc.right)+WorldView::cols-1)/WorldView::cols));
                    if(v.world.contains(l,y)) row(y,l,end);
                    l=end;
                }
            }
        }
        std::sort(runs.begin(),runs.end(),[](const RECT &a,const RECT &b) {
            return std::tie(a.top,a.left)<std::tie(b.top,b.left);
        });
        std::size_t n=0;
        for(auto r:runs) {
            if(r.left>=r.right) continue;
            if(n && runs[n-1].top==r.top && runs[n-1].right>=r.left)
                runs[n-1].right=std::max(runs[n-1].right,r.right);
            else runs[n++]=r;
        }
        if(!n) return;
        auto bytes=sizeof(RGNDATAHEADER)+n*sizeof(RECT);
        // DWORD storage provides alignment for the RGNDATAHEADER and RECT.
        std::vector<DWORD> buf((bytes+sizeof(DWORD)-1)/sizeof(DWORD));
        auto data=reinterpret_cast<RGNDATA*>(buf.data());
        data->rdh={sizeof(RGNDATAHEADER),RDH_RECTANGLES,DWORD(n),DWORD(n*sizeof(RECT)),{0,0,rc.right,rc.bottom}};
        std::memcpy(data->Buffer,runs.data(),n*sizeof(RECT));
        HRGN region=ExtCreateRegion(nullptr,DWORD(bytes),data);
        if(!region) return;
        if(!mask.empty()) {
            auto modify=[&](int left,int top,int right,int bottom,int op) {
                HRGN r=CreateRectRgn(left,top,right,bottom);
                if(!r) return false;
                bool ok=CombineRgn(region,region,r,op)!=ERROR;DeleteObject(r);return ok;
            };
            for(auto &r:mask) if(!modify(r.left,r.top,r.right,r.bottom,RGN_DIFF)) {DeleteObject(region);return;}
            for(auto &b:next) if(!modify(int(std::ceil(b.l)),int(std::ceil(b.t)),
                    int(std::ceil(b.r)),int(std::ceil(b.b)),RGN_OR)) {DeleteObject(region);return;}
        }
        // Even a nonstandard ROI underneath one of our drawings never becomes
        // a mouse target. The actual minimap is always independent and passive.
        if(!v.overview && !v.world.valid()) {
            auto m=v.layout.map;auto cut=CreateRectRgn(m.x,m.y,m.x+m.w,m.y+m.h);
            bool ok=cut && CombineRgn(region,region,cut,RGN_DIFF)!=ERROR;
            if(cut) DeleteObject(cut);
            if(!ok) {DeleteObject(region);return;}
        }
        if(release_only) {
            // During release grace keep only the originally pressed button or
            // glyph, never the entire interactive toolbar. The hit routine still
            // rechecks the topmost exact identity in the unfiltered render list.
            const auto *press=down?&*down:up?&*up:nullptr;
            HRGN keep{};
            if(press && press->click.projected) {
                auto it=std::find_if(markers.begin(),markers.end(),[&](const auto &m){
                    return m.part==press->a.part && m.index==press->a.index && m.official_id==press->a.official_id;
                });
                if(it!=markers.end()) keep=CreateEllipticRgn(int(std::floor(it->x-radius)),int(std::floor(it->y-radius)),
                    int(std::ceil(it->x+radius+1)),int(std::ceil(it->y+radius+1)));
            } else if(press) {
                for(auto &b:next) if(b.action==press->a && press->x>=b.l && press->x<b.r && press->y>=b.t && press->y<b.b) {
                    keep=CreateRectRgn(int(std::ceil(b.l)),int(std::ceil(b.t)),int(std::ceil(b.r)),int(std::ceil(b.b)));break;
                }
            }
            const bool ok=keep && CombineRgn(region,region,keep,RGN_AND)!=ERROR;
            if(keep) DeleteObject(keep);
            if(!ok) {DeleteObject(region);return;}
        }
        if(!SetWindowRgn(input.window,region,FALSE)) {DeleteObject(region);return;}
        hit_radius=radius;game_x=pos.x;game_y=pos.y;client_width=rc.right;client_height=rc.bottom;boxes=std::move(next);pins=markers;active_masks=mask;
        if(!input.set_interactive(!release_only || bool(down))) {off();return;}
        if(!SetWindowPos(input.window,HWND_TOPMOST,pos.x,pos.y,rc.right,rc.bottom,SWP_NOACTIVATE|SWP_SHOWWINDOW)) {
            // The input window may have accepted the style change before a
            // move/show failure. Restore pass-through even if 'shown' wasn't set.
            input.set_interactive(false);
            ShowWindow(input.window,SW_HIDE);off();return;
        }
        alive=input.shown=true;release_region=release_only;update.ok=true;
        auto valid=[&](const ClickStamp &p) {
            if(!p.click.projected) return true;
            auto c=identity(p.a);
            return c && c->projected && c->world_epoch==p.click.world_epoch && pin_drift_ok(p.click.pin_x,p.click.pin_y,c->pin_x,c->pin_y);
        };
        if(down && !valid(*down)){down.reset();++diag.drop;}
        if(up && !valid(*up)){up.reset();++diag.drop;}
    }
    std::optional<HudClick> take_click() {
        if(!up) return {};
        const bool allowed=hit(up->x,up->y,up->button,true)==up->a;
        auto c=std::exchange(up,std::nullopt);
        if(!allowed || c->generation!=generation) {++diag.drop;return {};}
        auto check=identity(c->a);
        if(!check || check->world_epoch!=c->click.world_epoch || check->revision!=c->click.revision || check->route_key!=c->click.route_key ||
           check->official_map!=c->click.official_map || check->official_pin!=c->click.official_pin ||
           check->official_old!=c->click.official_old || check->old_state!=c->click.old_state || check->part!=c->click.part || check->index!=c->click.index || (c->click.projected && (!check->projected || !pin_drift_ok(c->click.pin_x,c->click.pin_y,check->pin_x,check->pin_y)))) {++diag.drop;return {};}
        ++diag.ok;return c->click;
    }
    ComPtr<ID2D1Bitmap1> hover_thumb;
    const Point *hover_point{};
    ComPtr<ID2D1Bitmap1> thumb;
    int thumb_id{-1};
    enum class Detail {none,remote,teleport,point};
    Detail detail{Detail::none},loaded{Detail::none};
    // Text shaping of immutable P labels is a device-init cost, not a
    // per-marker, per-camera-frame allocation.
    struct Badge {ComPtr<IDWriteTextLayout> layout;float width{};};
    std::array<Badge,256> badges;
    void prepare_badges(const Series &s) {
        for(int i=0;i<int(s.parts.size());++i) if(s.parts[i].available()) {
            auto text=part_label(s.parts[i].number);
            auto &badge=badges.at(i);
            badge.width=6.f*float(text.size())+6.f;
            check(dev.text->CreateTextLayout(text.c_str(),UINT32(text.size()),dev.badge.Get(),
                                              badge.width,14.f,badge.layout.ReleaseAndGetAddressOf()));
        }
    }
    View last{};
    Theme ink_theme{Theme::itto};
    bool dirty{true};
    explicit Impl(const Route &r):route(r){}
    ~Impl(){release();}
    void release() {
        pin_motion={};pins_ready=false;selected.reset();off();input.reset();hover_thumb.Reset();hover_point=nullptr;
        thumb.Reset(); thumb_id=-1;loaded=detail=Detail::none;
        for(auto &badge:badges) badge.layout.Reset();
        path.reset(); compass.reset(); card.reset(); board.reset(); world.reset(); dev=Device{}; dirty=true;
    }
    void hide() { pin_motion={};pins_ready=false;selected.reset();off();path.hide(); compass.hide(); card.hide(); board.hide(); world.hide(); dirty=true; }
    std::vector<MarkerGrid::Marker> world_points;
    std::vector<std::uint8_t> world_cells;
    std::array<const Point*,256> wide_anchors{};
    static bool same_projection(const WorldView &a,const WorldView &b) {
        return a.valid() && b.valid() && a.x==b.x && a.y==b.y && a.scale==b.scale &&
               a.width==b.width && a.height==b.height && a.layer==b.layer && a.visible==b.visible;
    }
    static D2D1_POINT_2F at(XY u) {return Point2F(float(u.x),float(u.y));}
    // Only genuine forward footprints earn solid red/gold ink and chevrons.
    // A reverse traversal is geometrically recorded, not verified in reverse.
    // Never put a solid halo behind a dashed estimate or connector.
    void trail_stroke(Layer &l,D2D1_POINT_2F a,D2D1_POINT_2F b,TrailInk ink) {
        if(ink==TrailInk::forward) {
            l.dc->DrawLine(a,b,l.color(0x251720,.92f),6.8f);
            l.dc->DrawLine(a,b,l.color(0xffda8c,.96f),5.f);
            l.dc->DrawLine(a,b,l.color(0xc83438,.99f),2.9f);
        } else if(ink==TrailInk::reverse) {
            l.dc->DrawLine(a,b,l.color(0xf4b487,.95f),3.0f,dev.dashed.Get());
        } else if(ink==TrailInk::hint) {
            l.dc->DrawLine(a,b,l.color(0xffedcf,.92f),1.6f,dev.dashed.Get());
        } else if(ink==TrailInk::estimate) {
            l.dc->DrawLine(a,b,l.color(0x39e9f8,.57f),2.7f,dev.dashed.Get());
        }
    }
    static bool raw_video_edge(const View &v,size_t i) {
        const auto *pair=v.leg->recorded_pair(i);
        return pair && UpTrailGraph::valid_forward(pair[0],pair[1],v.ppm);
    }
    void draw_world(const View &v) {
        const auto &projection=v.world;
        auto project=[&](const Waypoint &p){return XY{projection.sx(p.x),projection.sy(p.y)};};
        using R=hud::PinRole;
        const float physical_dpi=v.demo?1.f:std::clamp(GetDpiForWindow(v.game)/96.f,1.f,2.25f);
        const auto size=[&](R role){return hud::world_pin_radius(role,physical_dpi,projection.scale);};
        const float radius=size(R::route);
        const auto *target=v.custom?v.custom:v.leg->target();
        const auto *anchor=v.gps || v.custom?nullptr:v.leg->anchor();
        world.begin(true);
        hud::Nearest<MarkerGrid::Marker,hud::official_world_limit> official;
        world_points.clear();drawn_pins.clear();world_ui.clear();passive_map.clear();
        auto passive=[&](D2D1_RECT_F b) {
            passive_map.push_back({int(std::floor(b.left)),int(std::floor(b.top)),int(std::ceil(b.right)),int(std::ceil(b.bottom))});
        };
        int done{},here{},away{};
        v.markers->visit(*v.session,projection.layer,projection.x,projection.y,
            projection.width*.5*projection.scale,projection.height*.5*projection.scale,
            v.show_other_parts_markers,v.show_official_pins,[&](MarkerGrid::Marker p) {
                auto u=project(*p.point);
                if(!projection.contains(u.x,u.y) || !visible_completion(v.hide_completed,p.state,p.part==v.session->current() && p.index==v.current) ||
                   !show_marker(v.marker_filter,kind_of(p.point->kind),p.part,p.index,
                    v.session->current(),v.current)) return;
                if(p.part<0) {official.add(p);return;}
                (p.part==v.session->current()?here:away)++;
                done+=p.state==1;
                // Focus has its own drawing pass and cannot be evicted.
                if((!v.custom && p.part==v.session->current() && p.index==v.current) || (v.custom && p.point==v.custom)) return;
                if(world_points.size()<4096) world_points.push_back(p);
            });
        const double pitch=2.*radius+4.;
        const int ncols=int(std::ceil(projection.width/pitch)),nrows=int(std::ceil(projection.height/pitch));
        world_cells.assign(std::size_t(ncols)*nrows,0);
        auto screen_cell=[&](XY p) {
            const int col=std::clamp(int(p.x/pitch),0,ncols-1),row=std::clamp(int(p.y/pitch),0,nrows-1);
            return std::size_t(row)*ncols+col;
        };
        const bool focus_visible=target && target->layer==projection.layer &&
            projection.contains(projection.sx(target->x),projection.sy(target->y));
        if(focus_visible) world_cells[screen_cell(project(*target))]=1;
        const bool wide_zoom=hud::world_aggregate_zoom(projection);
        int symbols=0,badges_drawn=0;
        struct WideCandidate {const Point *p{};int index{-1};};
        std::array<WideCandidate,256> candidates{};
        struct PlannedRoute { const MarkerGrid::Marker *m; XY u; };
        std::array<PlannedRoute,720> routes;
        // Reserve anchor cells before route thinning; choose route centers before
        // the official underlay is emitted, regardless of whether pins pass through.
        auto reserve_anchor=[&](XY u){if(projection.contains(u.x,u.y)) world_cells[screen_cell(u)]=1;};
        if(anchor && anchor->layer==projection.layer) reserve_anchor(project(*anchor));
        if(v.gps && v.plan && (v.plan->teleport || v.plan->suggestion) && target && target->layer==projection.layer)
            reserve_anchor({projection.sx(v.plan->anchor.x),projection.sy(v.plan->anchor.y)});
        // Current incomplete > current complete > other incomplete > other
        // complete. Stable cell thinning is at original anchors, never a
        // cluster centroid or a position that drifts during pan.
        for(int rank=0;rank<4;++rank) for(const auto &m:world_points) {
            const bool current=m.part==v.session->current();
            if(rank!=(current?0:2)+(m.state==1?1:0) || symbols==720) continue;
            auto u=project(*m.point);
            if(!current && wide_zoom) {
                auto &candidate=candidates[m.part];
                const bool inside_margin=u.x>38 && u.y>25 && u.x<world.w-38 && u.y<world.h-25;
                if(inside_margin && (m.point==wide_anchors[m.part] ||
                   (candidate.p!=wide_anchors[m.part] && (!candidate.p || m.index<candidate.index)) ||
                   !candidate.p)) candidate={m.point,m.index};
            }
            const auto cell=screen_cell(u);
            if(world_cells[cell]) continue;
            world_cells[cell]=1; routes[symbols++]={&m,u};
        }
        const float phase=float(.5+.5*std::sin((v.phase/2)*std::numbers::pi/4.));
        Waypoint chain_space;
        if(const int idx=v.session->navigation().index();idx>=0)chain_space=route.points.at(idx);
        chain_space.layer=projection.layer;
        int sequences=0;
        auto glyph=[&](XY u,Kind kind,R role,int state,int part,int index,std::string_view id,bool interactive=true,const Waypoint *where=nullptr) {
            const bool inspectable=interactive && pins_ready;
            const bool hot=inspectable && ((selected && selected->matches(part,index,id)) ||
                ((hover.kind==HudActionKind::toggle_item_done || hover.kind==HudActionKind::toggle_official_pin_done ||
                  hover.kind==HudActionKind::inspect_pin) && hover.part==part && hover.index==index && hover.official_id==id));
            const auto q=at(u);
            const float art_r=size(role)*(hot?1.24f:1.f);
            auto fits_stamp=[&](const hud::CornerStamp &g){
                const float x=q.x+g.dx,y=q.y+g.dy,r=g.r+1;
                return projection.contains(x-r,y-r) && projection.contains(x+r,y-r) &&
                       projection.contains(x-r,y+r) && projection.contains(x+r,y+r);
            };
            const int tag=where && fits_stamp(hud::corner_stamp(art_r,true))?hud::sublayer_tag(*where):0;
            int ordinal=0;
            if(where && v.show_part_chain && index>=0 && part==v.session->current() && state!=1 &&
               where->same_space(chain_space) && projection.scale<=1.85 &&
               sequences<(focus_visible && role!=R::focus?47:48) &&
               fits_stamp(hud::corner_stamp(art_r,false,int(std::to_wstring(index+1).size())))) {
                ++sequences;ordinal=index+1;
            }
            const auto m=draw_map_pin(dev,world,q,kind,role,size(role),state,hot,phase,
                                      v.custom!=nullptr,v.theme==Theme::minimal,tag,ordinal);
            world.damage(q.x-m.ink_radius,q.y-m.ink_radius,q.x+m.ink_radius,q.y+m.ink_radius);
            if(inspectable) drawn_pins.push_back({q.x,q.y,part,index,id,kind,state,m.ink_radius,m.opaque_radius});
        };
        // A catalog-order preview only: below every route, pin and label.
        // It does not read or feed the navigator's graph/plan. Match the
        // physical layer and the same active realm as MarkerGrid::visit().
        if(v.show_part_chain)hud::part_chain(route.points,v.session->navigation().pending(),chain_space,[&](int i,int j){
            const auto &a=route.points[i],&b=route.points[j];
            hud::world_stroke(projection,project(a),project(b),[&](XY p,XY q){
                world.dc->DrawLine(at(p),at(q),world.color(0xe5c987,.45f),1.4f,dev.dashed.Get());
                world.damage(float(std::min(p.x,q.x)-2),float(std::min(p.y,q.y)-2),
                             float(std::max(p.x,q.x)+2),float(std::max(p.y,q.y)+2));
            });
        });
        std::array<std::size_t,hud::official_world_limit> used_cells{};
        int used=0;
        const float official_pitch=2.f*size(R::official)+4.f;
        const size_t official_cols=size_t(std::ceil(projection.width/official_pitch));
        for(int i=0;i<official.count;++i) {
            const auto &m=official.items[i];auto u=project(*m.point);
            if(focus_visible && v.custom && m.point==v.custom) continue;
            auto near_route_anchor=[&](XY v){return hud::route_over_official(u.x-v.x,u.y-v.y);};
            if((focus_visible && (!v.custom || v.custom_part>=0) && near_route_anchor(project(*target))) ||
                std::any_of(routes.begin(),routes.begin()+symbols,[&](const auto &p){return near_route_anchor(p.u);})) continue;
            if(projection.scale>3.) {
                const size_t cell=size_t(u.y/official_pitch)*official_cols+size_t(u.x/official_pitch);
                if(std::find(used_cells.begin(),used_cells.begin()+used,cell)!=used_cells.begin()+used) continue;
                used_cells[used++]=cell;
            }
            glyph(u,kind_of(m.point->kind),R::official,m.state,-1,-1,m.point->id,true,m.point);
        }
        double arrow_phase=22.;
        int arrows=0;
        auto stroke=[&](const Waypoint &a,const Waypoint &b,TrailInk ink) {
            if(a.layer!=projection.layer || !a.same_space(b) || !same_segment(a,b)) return;
            hud::world_stroke(projection,project(a),project(b),[&](XY p,XY q) {
                world.damage(float(std::min(p.x,q.x)-5),float(std::min(p.y,q.y)-5),
                             float(std::max(p.x,q.x)+5),float(std::max(p.y,q.y)+5));
                trail_stroke(world,at(p),at(q),ink);
                if(ink!=TrailInk::forward || arrows==30) return;
                const double dx=q.x-p.x,dy=q.y-p.y,len=std::hypot(dx,dy);
                if(len<.1) return;
                const double x=dx/len,y=dy/len;
                for(;arrow_phase<len && arrows<30;arrow_phase+=47.) {
                    const XY tip{p.x+arrow_phase*x,p.y+arrow_phase*y};
                    const XY a{tip.x-7*x-4*y,tip.y-7*y+4*x},b{tip.x-7*x+4*y,tip.y-7*y-4*x};
                    if(!projection.contains(a.x,a.y) || !projection.contains(b.x,b.y) ||
                       !projection.contains(tip.x,tip.y)) continue;
                    ++arrows;
                    world.damage(float(tip.x-12),float(tip.y-12),float(tip.x+12),float(tip.y+12));
                    for(float width:{4.2f,1.9f}) {
                        auto color=world.color(width>3?0x171727:0xfff9e4,.96f);
                        world.dc->DrawLine(at(a),at(tip),color,width);
                        world.dc->DrawLine(at(b),at(tip),color,width);
                    }
                }
                arrow_phase-=len;
            });
        };
        const auto &leg=v.leg->path();
        if(v.gps && v.plan && target && target->layer==projection.layer) {
            const auto stride=std::max<size_t>(1,(v.plan->path.size()+2047)/2048);
            for(size_t i=v.first_edge;i<v.plan->path.size();i+=stride) {
                auto ink=trail_ink(*v.plan,i,v.ppm);
                if(ink==TrailInk::none) continue;
                const auto a=i==v.first_edge?v.first_point:v.plan->path[i-1],b=v.plan->path[i];
                Waypoint p=*target,q=*target;p.x=a.x;p.y=a.y;q.x=b.x;q.y=b.y;
                stroke(p,q,ink);
            }
        } else if(!v.gps && !v.custom && !leg.empty()) {
            // Omit excess edges, never replace them with long synthetic chords.
            const auto stride=std::max<size_t>(1,(leg.size()+1023)/1024);
            for(size_t i=1;i<leg.size();i+=stride)
                if(raw_video_edge(v,i)) stroke(leg[i-1],leg[i],TrailInk::forward);
        }

        auto reserve_badge=[&](D2D1_RECT_F box) {
            if(!projection.contains(box.left,box.top) || !projection.contains(box.right,box.top) ||
               !projection.contains(box.left,box.bottom) || !projection.contains(box.right,box.bottom)) return false;
            const int left=std::clamp(int(box.left/pitch),0,ncols-1),right=std::clamp(int(box.right/pitch),0,ncols-1);
            const int top=std::clamp(int(box.top/pitch),0,nrows-1),bottom=std::clamp(int(box.bottom/pitch),0,nrows-1);
            for(int j=top;j<=bottom;++j) for(int i=left;i<=right;++i)
                if(world_cells[std::size_t(j)*ncols+i]) return false;
            for(int j=top;j<=bottom;++j) for(int i=left;i<=right;++i) world_cells[std::size_t(j)*ncols+i]=1;
            world.damage(box);passive(box);
            return true;
        };
        auto put_badge=[&](XY u,float w,auto draw) {
            // Four deterministic placements, all outside the anchor glyph.
            // First reserve the whole rectangle; nothing drifts into a pin.
            const float x=float(u.x),y=float(u.y);
            for(float d:{1.f,-1.f,2.f,-2.f}) {
                const float cy=y+(std::abs(d)>1?d*(radius+7):0);
                const float left=x+(d>0?1.f:-1.f)*(radius+pitch+3+w/2)-w/2;
                const auto box=RectF(left,cy-7,left+w,cy+7);
                if(reserve_badge(box)) {draw(box);return true;}
            }
            return false;
        };
        if(v.gps && v.plan && (v.plan->teleport || v.plan->suggestion) && target && target->layer==projection.layer) {
            const auto &a=v.plan->anchor;
            XY u{projection.sx(a.x),projection.sy(a.y)};
            if(projection.contains(u.x,u.y)) {
                glyph(u,Kind::other,R::teleport,0,-1,-1,{},false);
                put_badge(u,138,[&](D2D1_RECT_F box) {world.pill(box,5,0x163a41,.94f);
                    world.text((v.plan->suggestion?L"参考锚点 · ":L"推荐传送 · ")+compact(wide(v.plan->anchor_label),8),dev.badge.Get(),box,0xc7fffa);});
            }
        }
        if(anchor && anchor->layer==projection.layer) {
            auto u=project(*anchor);
            if(projection.contains(u.x,u.y)) {
                glyph(u,Kind::other,R::teleport,0,-1,-1,{},false);
                if(v.feedback.teleport) {
                    const auto text=L"传送至 "+compact(wide(anchor->label),12);
                    put_badge(u,std::min(176.f,12.f*text.size()+10.f),[&](D2D1_RECT_F box) {
                        world.pill(box,5,0x103448,.94f);world.text(text,dev.badge.Get(),box,0xbcfaff);
                    });
                }
            }
        }
        for(int i=0;i<symbols;++i) {
            const auto &m=*routes[i].m;
            glyph(routes[i].u,kind_of(m.point->kind),m.part==v.session->current()?R::route:R::other,m.state,m.part,m.index,{},true,m.point);
        }
        if(wide_zoom) {
            for(int part=0;part<int(v.session->series().parts.size()) && badges_drawn<32;++part) {
                const auto &candidate=candidates[part];
                wide_anchors[part]=candidate.p;
                const auto *nav=v.session->at(part);
                if(!candidate.p || !nav) continue;
                const auto text=part_label(v.session->series().parts[part].number)+L" · 余 "+
                                std::to_wstring(nav->remaining());
                if(put_badge(project(*candidate.p),float(text.size()*7+12),[&](D2D1_RECT_F box) {
                    world.pill(box,5,0x172b3d,.93f);world.text(text,dev.badge.Get(),box,0xdeefff);
                })) ++badges_drawn;
            }
        } else {
            for(const auto &m:world_points) {
                if(m.part==v.session->current() || badges_drawn==64 || m.state==1) continue;
                const auto &b=badges[m.part];
                if(put_badge(project(*m.point),b.width,[&](D2D1_RECT_F box) {
                    world.pill(box,4,0x111d2a,.85f);
                    world.dc->DrawTextLayout(Point2F(box.left,box.top),b.layout.Get(),world.color(0xdaf5ff),
                                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
                })) ++badges_drawn;
            }
        }
        if(focus_visible) {
            auto u=project(*target);
            const auto state=!v.custom?0:v.custom_part>=0?v.session->at(v.custom_part)->state(v.custom_index):v.session->official_state(target->id);
            const int part=v.custom?v.custom_part:v.session->current();
            const int index=v.custom?v.custom_index:v.current;
            const bool official_focus=v.custom && part<0;
            glyph(u,kind_of(target->kind),R::focus,state,part,official_focus?-1:index,
                  official_focus?std::string_view(target->id):std::string_view{},!official_focus || v.show_official_pins,target);
        }
        const float width=float(world.w),height=float(world.h);
        const float dpi=(v.demo?1.f:std::clamp(GetDpiForWindow(v.game)/96.f,.75f,2.5f))*v.hud_scale/100.f;
        // Two short eased slides, old panel out then new one in. During motion
        // the tabs/chips are paint only, never stale floating hit targets.
        const auto age=drawer_motion_start?GetTickCount64()-drawer_motion_start:180ULL;
        const bool moving=age<180;
        const bool display_collapsed=(moving && age<90)?!drawer_collapsed:drawer_collapsed;
        auto f=map_drawer(width,height,dpi,controls(v),display_collapsed,v.edit_mode,v.pin_pass,true);
        if(moving) {
            float t=age<90?float(age)/90:float(180-age)/90;
            const float dx=-f.panel.r*t*t*(3-2*t);
            f.panel.l+=dx;f.panel.r+=dx;
            for(auto &b:f.buttons)b.x+=dx;
        } else drawer_motion_start=0;
        const bool minimal=v.theme==Theme::minimal;
        const UINT rim=minimal?0x75f4dc:0xd6b472,fg=minimal?0xd6fff7:0xffedc6;
        auto drect=[](UiBox b){return RectF(b.l,b.t,b.r,b.b);};
        auto panel=[&](UiBox b,float r){
            auto z=drect(b);passive(z);
            // Damage is deliberately larger than the passive body mask. A
            // translucent shadow must neither swallow pins nor extend buttons.
            world.damage(world.glass_panel(z,r,minimal,f.s));
        };
        auto paint_button=[&](const ButtonRect &b,bool secondary=false) {
            LocalTransform units(world,b.x,b.y,f.s);auto local=b;local.x=local.y=0;local.w/=f.s;local.h/=f.s;
            chip(world,local,local.icon_kind,local.show_icon,local.primary,secondary);
        };
        if(f.s>0) {
            auto b=f.pill;panel(b,19*f.s);
            {
                LocalTransform units(world,b.l,b.t,f.s);float right=(b.r-b.l)/f.s;
                if(minimal) map_icon(dev,world,Point2F(22,19),Kind::chest,17);
                else portrait(dev,world,22,19,24,UshiMood::happy,.50f);
                auto status=v.custom
                    ? L"自由导航 · "+compact(v.custom->label.empty()?std::wstring(kind_title(kind_of(v.custom->kind))):wide(v.custom->label),12)
                    : part_label(v.session->part().number)+L" "+hud::clean_part_title(wide(v.session->part().title))+
                        L" · 剩 "+std::to_wstring(v.session->navigation().remaining())+L" 个";
                status+=v.official_total
                    ? L"  │  官方 "+std::to_wstring(v.session->official_count())+L"/"+std::to_wstring(v.official_total)
                    : L"  │  无官方点位";
                status+=L"  │  左键详情 · 右键快标";
                world.text(status,dev.center_small.Get(),RectF(39,0,right-10,38),fg);
            }
            auto d=f.panel;panel(d,10*f.s);
            {
                LocalTransform units(world,d.l,d.t,f.s);
                if(!f.collapsed) {
                    if(minimal)map_icon(dev,world,Point2F(24,24),Kind::chest,23);
                    else portrait(dev,world,24,24,28,UshiMood::happy,.58f);
                    world.text(L"至冬寻宝筛选",dev.title.Get(),RectF(45,6,195,40),fg);
                    auto legend=[&](float y,const wchar_t *name){
                        world.text(name,dev.badge.Get(),RectF(7,y,70,y+15),rim);
                        world.dc->DrawLine(Point2F(72,y+8),Point2F(226,y+8),world.color(rim,.34f),1);
                    };
                    legend(44,L"寻宝类别");legend(166,L"地图显示");legend((f.action_title_y-d.t)/f.s,L"行动手账");
                } else {
                    world.pill(RectF(3,18,6,86),1.5f,rim,.9f);
                    world.text(L"▶",dev.center_label.Get(),RectF(0,12,46,40),rim);
                    world.text(L"筛",dev.center_label.Get(),RectF(0,42,46,64),fg);
                    world.text(L"选",dev.center_label.Get(),RectF(0,64,46,86),fg);
                }
            }
            if(!moving)world_ui=f.buttons;
            if(!f.collapsed)for(auto &btn:f.buttons)paint_button(btn);
        }
        if(v.feedback.cue==Cue::official_marked || v.feedback.cue==Cue::official_restored || v.feedback.cue==Cue::official_undo) {
            float w=std::min(355.f,width);auto box=RectF((width-w)*.5f,height-42.f,(width+w)*.5f,height-10.f);
            world.damage(box);passive(box);world.pill(box,8,0x162b36,.93f);
            world.text(cue_text(v.theme,v.feedback).data(),dev.small.Get(),RectF(box.left+8,box.top,box.right,box.bottom),0xd5f5de);
        }
        if(!v.telemetry.empty() && f.s>0) {
            float top=std::min(height-52,f.panel.b+5);auto box=RectF(8,top,std::min(width,342.f),top+48);
            passive(box);world.damage(box);world.pill(box,6,0x132536,.91f);
            world.text(v.telemetry,dev.normal.Get(),RectF(box.left+6,top,box.right,box.bottom),0xd5edf5);
        }
        // Snapshot real projected and visible identities AFTER base labels and
        // drawer, BEFORE a selected card's own masking subtracts nearby pin halos.
        drop_covered_pins(drawn_pins,passive_map);
        visible_pins=drawn_pins;
        const auto fixed_masks=passive_map.size();
        UiBox spot_bounds{};
        auto by_id=[&](int part,int index,std::string_view id) {
            return std::find_if(visible_pins.begin(),visible_pins.end(),[&](const auto &m){
                return m.part==part && m.index==index && m.official_id==id;
            });
        };
        if(selected && f.s>0) {
            auto it=by_id(selected->part,selected->index,selected->official_id);
            if(it==visible_pins.end() || !selected->stays(it->x,it->y,v.world.layer)) selected.reset();
            else {
                const auto *part=it->part<0?nullptr:&v.session->series().parts.at(it->part);
                const auto *pin=part?&part->route->points.at(it->index):v.markers->official(it->official_id);
                if(!pin)selected.reset();
                else {
                    if(pin!=hover_point) {
                        hover_point=pin;hover_thumb.Reset();
                        if(part && !pin->thumbnail.empty() && dev.wic) try {
                            decode(dev,world.dc.Get(),part->route->read_thumb(pin->thumbnail),hover_thumb);
                        } catch(...) {hover_thumb.Reset();}
                    }
                    HudAction toggle{part?HudActionKind::toggle_item_done:HudActionKind::toggle_official_pin_done,
                        it->part,it->index,MarkerFilter::all,it->official_id};
                    auto nav=toggle;nav.kind=part?HudActionKind::jump_item:HudActionKind::nav_official;
                    std::wstring video;
                    if(!v.demo && part && part->available() && pin->t>0 && part->route->part==part->number &&
                       part->route->bvid==v.session->series().bvid &&
                       !hud::bilibili_timestamp_url(part->route->bvid,part->number,pin->t).empty())
                        video=L"▶ 跳转影月月攻略 "+hud::format_mmss(pin->t);
                    const bool has_video=!video.empty();
                    auto sc=spot_card_layout(it->x,it->y,width,height,f,bool(hover_thumb),toggle,nav,it->state==1,has_video,std::move(video));
                    if(sc.box.visible()) {
                        auto b=spot_bounds=sc.box;panel(b,12*f.s);
                        {
                            LocalTransform units(world,b.l,b.t,f.s);
                            const float w=(b.r-b.l)/f.s,h=(b.b-b.t)/f.s;UINT tint=hud::tone(it->kind);
                            world.pill(RectF(3,12,6,h-12),1.5f,tint);
                            world.dc->FillEllipse(D2D1::Ellipse(Point2F(29,26),16,16),world.color(tint,.19f));
                            map_icon(dev,world,Point2F(29,26),it->kind,26);
                            auto label=(part?part_label(part->number)+L"  #"+std::to_wstring(it->index+1):std::wstring(L"官方点位"))+
                                L"  "+std::wstring(kind_title(it->kind));
                            world.text(label,dev.label.Get(),RectF(52,7,w-106,43),fg);
                            world.pill(RectF(w-101,15,w-42,36),9,it->state==1?0x255449:it->state==2?0x603830:0x473c32);
                            world.text(it->state==1?L"已收集":it->state==2?L"已跳过":L"待收集",dev.badge.Get(),RectF(w-101,15,w-42,36),
                                it->state==1?0xb7ffd5:it->state==2?0xffb193:0xffe5ac);
                            if(hover_thumb) {
                                constexpr float ih=139,iw=ih*16/9;
                                auto img=RectF((w-iw)/2,48,(w+iw)/2,48+ih);
                                auto frame=RectF(img.left-2,img.top-2,img.right+2,img.bottom+2);
                                world.pill(frame,2.f,minimal?0x162b3b:0x282128);
                                // Center-crop the source; never distort a non-16:9 image.
                                auto sz=hover_thumb->GetSize();float sw=std::min(sz.width,sz.height*16/9),sh=sw*9/16;
                                auto src=RectF((sz.width-sw)/2,(sz.height-sh)/2,(sz.width+sw)/2,(sz.height+sh)/2);
                                world.dc->DrawBitmap(hover_thumb.Get(),&img,1.f,D2D1_INTERPOLATION_MODE_LINEAR,&src,nullptr);
                                world.dc->DrawRoundedRectangle(D2D1::RoundedRect(frame,2,2),world.color(rim,.8f),1.f);
                            }
                            const auto metrics=spot_metrics(bool(hover_thumb));
                            const float ty=metrics.hint_top;
                            const auto hint=wide(pin->hint.empty()?pin->label:pin->hint);
                            world.text(hint.empty()?L"暂无点位提示":hint,dev.hint.Get(),
                                       RectF(14,ty,w-14,ty+metrics.hint_h),minimal?0xe1eff7:0xeee4df);
                            world.dc->DrawLine(Point2F(12,metrics.divider()),Point2F(w-12,metrics.divider()),
                                               world.color(rim,.36f),1.f);
                        }
                        for(size_t i=0;i<sc.buttons.size();++i){
                            const auto &btn=sc.buttons[i];world_ui.push_back(btn);paint_button(btn,i==2);
                        }
                    } else selected.reset();
                }
            }
        } else if(selected) selected.reset();
        if(f.s>0 && !v.pin_pass && !v.world_held &&
           (hover.kind==HudActionKind::toggle_official_pin_done || hover.kind==HudActionKind::toggle_item_done) &&
           !(selected && selected->matches(hover.part,hover.index,hover.official_id))) {
            auto it=by_id(hover.part,hover.index,hover.official_id);
            if(it!=visible_pins.end()) {
                const Point *pin=it->part<0?v.markers->official(it->official_id):
                    &v.session->series().parts.at(it->part).route->points.at(it->index);
                const float w=236*f.s,h=68*f.s,gap=std::max(20.f,16*f.s);
                const UiBox blocked{it->x-gap,it->y-gap,it->x+gap,it->y+gap};
                const UiBox pick=selected?UiBox{selected->anchor_x-24,selected->anchor_y-24,selected->anchor_x+24,selected->anchor_y+24}:UiBox{};
                const float xl[]={it->x+gap,it->x-w-gap,it->x-w/2};
                const float yt[]={it->y-h/2,it->y-h-gap,it->y+gap};
                UiBox box;
                if(!box.visible() && width>=w+16 && height>=h+f.safe_top+8) {
                    for(float top:yt) {for(float left:xl) {
                        float x=std::clamp(left,8.f,width-w-8),y=std::clamp(top,f.safe_top,height-h-8);
                        UiBox b{x,y,x+w,y+h};
                        if(!overlaps(b,blocked) && !overlaps(b,pick) && !overlaps(b,f.panel) &&
                           !overlaps(b,f.pill) && !overlaps(b,spot_bounds)){box=b;break;}
                    } if(box.visible())break;}
                }
                if(pin && box.visible()){
                    panel(box,12*f.s);
                    LocalTransform units(world,box.l,box.t,f.s);
                    map_icon(dev,world,Point2F(17,16),it->kind,18);
                    world.text(std::wstring(kind_title(it->kind))+
                        (it->state==1?L" · 已收集":it->state==2?L" · 已跳过":L" · 待收集"),
                        dev.small.Get(),RectF(32,3,230,26),fg);
                    auto hint=wide(pin->hint.empty()?pin->label:pin->hint);
                    world.text(hint.empty()?L"暂无点位提示":compact(hint,18),dev.tiny.Get(),RectF(10,25,228,46),0xe3dbe2);
                    world.text(L"左键详情 · 右键快标",dev.tiny.Get(),RectF(10,45,228,66),rim);
                }
            }
        }
        // Passive chrome and card images never intercept the mouse. Only scoped
        // glyph disks and the painted, enabled control rects are input targets.
        std::erase_if(drawn_pins,[&](const auto &p){
            for(size_t i=fixed_masks;i<passive_map.size();++i){auto r=passive_map[i];
                if(p.x>=r.left && p.x<r.right && p.y>=r.top && p.y<r.bottom)return true;}
            return false;
        });
        world.end();
    }

    void draw_path(const View &v) {
        path.begin();
        if((v.pose.status==GT_LOCAL || v.pose.status==GT_GLOBAL) && v.pose.scale>0 &&
           std::isfinite(v.pose.rotation) && std::isfinite(v.pose.x) && std::isfinite(v.pose.y)) {
            const bool itto=v.theme==Theme::itto;
            const float dpi=v.demo?1.f:std::clamp(GetDpiForWindow(v.game)/96.f,1.f,2.25f);
            const hud::MiniProjection mini(v.pose,v.layout.map.w,path.w);
            const float center=float(mini.center),extent=v.layout.map.w*.5f,r=float(mini.radius);
            const double world_radius=mini.atlas_radius;
            auto nearby=(v.gps || v.custom)?RouteSlice{}:v.leg->slice(v.pose,world_radius);
            auto markers=v.markers->query(*v.session,v.pose,world_radius,v.show_other_parts_markers,v.marker_filter,v.hide_completed);
            auto offset=[&](const Waypoint &p) {return mini.offset(p);};
            auto pixel=[&](XY p){return Point2F(float(p.x)+center,float(p.y)+center);};
            const auto *mini_goal=v.custom?v.custom:v.leg->target();
            const auto focus_xy=mini_goal?offset(*mini_goal):XY{};
            const bool local_focus=mini_goal && mini_goal->layer==v.pose.layer && std::hypot(focus_xy.x,focus_xy.y)<=r;
            using R=hud::PinRole;
            // Reserve anchors in semantic priority order before painting in
            // z-order. Nearer anchors win within a tier; focus bypasses culling.
            std::array<hud::MiniAnchor,1+32+MarkerGrid::foreign_limit+hud::official_mini_limit> occupied{};
            size_t used=0;
            if(local_focus)occupied[used++]={focus_xy.x,focus_xy.y};
            auto reserve=[&](const Waypoint &p){
                const auto u=offset(p);
                if(!hud::minimap_pin_spacing_ok(u.x,u.y,{occupied.data(),used},14.f*dpi))return false;
                occupied[used++]={u.x,u.y};return true;
            };
            std::array<bool,32> local_ink{};
            std::array<bool,MarkerGrid::foreign_limit> other_ink{};
            for(int done:{0,1})for(int j=0;j<markers.here;++j){
                auto &m=markers.local[j];
                if((m.state==1)==bool(done) && (!local_focus || m.point!=mini_goal))local_ink[j]=reserve(*m.point);
            }
            for(int j=0;j<markers.away;++j){
                auto &m=markers.other[j];if(!local_focus || m.point!=mini_goal) other_ink[j]=reserve(*m.point);
            }
            if(v.show_official_pins) {
                hud::Nearest<MarkerGrid::Marker,hud::official_mini_limit> official;
                v.markers->visit(*v.session,v.pose.layer,v.pose.x,v.pose.y,world_radius,world_radius,
                    false,true,[&](MarkerGrid::Marker m) {
                        if(m.part<0 && visible_completion(v.hide_completed,m.state,false) && m.distance2<=world_radius*world_radius &&
                           show_marker(v.marker_filter,kind_of(m.point->kind),m.part,m.index,v.session->current(),v.current)) official.add(m);
                    });
                for(int i=0;i<official.count;++i) {
                    const auto &m=official.items[i];
                    if(!reserve(*m.point))continue;
                    draw_map_pin(dev,path,pixel(offset(*m.point)),kind_of(m.point->kind),R::official,4.6f*dpi,m.state,false,0,false,!itto);
                }
            }
            hud::Chevrons arrows;
            auto stroke=[&](int edge,XY p,XY q,bool passed) {
                if(!clip_circle(p,q,r)) return;
                auto start=pixel(p),end=pixel(q);
                if(passed) path.dc->DrawLine(start,end,path.color(0xc4bfc7,.62f),2.f);
                else trail_stroke(path,start,end,TrailInk::forward);
                if(!passed) arrows.add(edge,p,q,r);
            };
            if(const auto *target=v.custom?v.custom:v.leg->target();v.gps && v.plan && target && v.pose.layer==target->layer) {
                // Bounded paint work for oversized user routes. Only thin out;
                // never join non-adjacent endpoints to fill a gap.
                const auto stride=std::max<size_t>(1,(v.plan->path.size()+2047)/2048);
                for(size_t i=v.first_edge;i<v.plan->path.size();i+=stride) {
                    const auto a=i==v.first_edge?v.first_point:v.plan->path[i-1],b=v.plan->path[i];
                    XY p=offset(Waypoint{a.x,a.y}),q=offset(Waypoint{b.x,b.y});
                    if(!clip_circle(p,q,r)) continue;
                    auto ink=trail_ink(*v.plan,i,v.ppm);
                    trail_stroke(path,pixel(p),pixel(q),ink);
                    if(ink==TrailInk::forward) arrows.add(int(i),p,q,r);
                }
            }
            for(int j=0;j<nearby.edge_count;++j) {
                int i=nearby.edges[j];
                if(!raw_video_edge(v,i)) continue;
                auto &u=v.leg->path()[i-1],&w=v.leg->path()[i];
                auto p=offset(u),q=offset(w);
                if(u.t<nearby.progress && w.t>nearby.progress) {
                    double t=(nearby.progress-u.t)/(w.t-u.t);
                    XY mid{p.x+t*(q.x-p.x),p.y+t*(q.y-p.y)};
                    stroke(i,p,mid,true);stroke(i,mid,q,false);
                } else stroke(i,p,q,w.t<=nearby.progress);
            }
            for(int j=0;j<arrows.count;++j) {
                auto &a=arrows.values[j];
                for(float width:{4.5f,2.2f}) for(auto tail:{a.first,a.second})
                    path.dc->DrawLine(pixel(tail),pixel(a.tip),path.color(width>3?0x1b1520:0xfffae5),width);
            }
            // A nearby *reference* beacon has no line to the target or player.
            // Render only in a confirmed matching surface minimap frame.
            if(v.plan && v.plan->suggestion && v.pose.layer==0) {
                auto w=Waypoint{v.plan->anchor.x,v.plan->anchor.y};
                auto a=offset(w);
                if(std::hypot(a.x,a.y)<r-8.) {
                    draw_map_pin(dev,path,pixel(a),Kind::other,R::teleport,7*dpi);

                }
            }
            // Outsiders are under the local symbols. Compact badges point
            // inward and are nudged away from the player's marker if possible.
            std::array<D2D1_RECT_F,MarkerGrid::foreign_limit> labels{};
            int nlabels=0;
            for(int j=0;j<markers.away;++j) {
                const auto &mark=markers.other[j];
                const auto &badge=badges[mark.part];
                auto xy=pixel(offset(*mark.point));
                if(!other_ink[j])continue;
                draw_map_pin(dev,path,xy,kind_of(mark.point->kind),R::other,5.f*dpi,mark.state,false,0,false,!itto);
                float side=xy.x>center?-1.f:1.f;
                float best=-1e8f;
                D2D1_RECT_F rect{};
                for(float dx:{side,-side}) for(float dy:{0.f,-14.f,14.f}) {
                    float x=xy.x+dx*(8*dpi+2+badge.width*.5f),y=xy.y+dy;
                    float e=std::abs(x-center)+badge.width*.5f,f=std::abs(y-center)+7;
                    float score=-(std::max(0.f,e*e+f*f-r*r)+std::abs(dy));
                    D2D1_RECT_F box=RectF(x-badge.width*.5f,y-7,x+badge.width*.5f,y+7);
                    if(box.left<center+9 && box.right>center-9 && box.top<center+9 && box.bottom>center-9)
                        score-=400;
                    for(int k=0;k<nlabels;++k) {
                        auto &q=labels[k];
                        if(box.left<q.right && box.right>q.left && box.top<q.bottom && box.bottom>q.top)
                            score-=100;
                    }
                    if(score>best) {best=score;rect=box;}
                }
                if(rect.left>=0 && rect.top>=0 && rect.right<=path.w && rect.bottom<=path.h) {
                    labels[nlabels++]=rect;
                    path.pill(rect,4,0x111d2a,.73f);
                    path.dc->DrawTextLayout(Point2F(rect.left,rect.top),badge.layout.Get(),
                                            path.color(0xcdeaf7,.93f),D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
            for(int j=markers.here-1;j>=0;--j) {
                const auto &mark=markers.local[j];
                auto xy=pixel(offset(*mark.point));
                if(!local_ink[j])continue;
                draw_map_pin(dev,path,xy,kind_of(mark.point->kind),R::route,6.f*dpi,mark.state,false,0,false,!itto);
            }
            if(local_focus) {
                const float phase=float(.5+.5*std::sin(v.phase*std::numbers::pi/8.));
                const int state=!v.custom?0:v.custom_part>=0?v.session->at(v.custom_part)->state(v.custom_index):v.session->official_state(v.custom->id);
                draw_map_pin(dev,path,pixel(focus_xy),kind_of(mini_goal->kind),R::focus,9.5f*dpi,state,false,phase,v.custom!=nullptr,!itto);
            }
            const UINT marker_tint=itto?paint::gold:paint::neutral;
            auto lock=pixel({0,0});
            path.dc->DrawEllipse(D2D1::Ellipse(lock,8,8),path.color(0x102237,.92f),4.f);
            path.dc->DrawEllipse(D2D1::Ellipse(lock,8,8),path.color(0xa7f6dd,.97f),1.7f);
            const Waypoint *bearing=v.feedback.teleport?static_cast<const Waypoint *>(v.leg->anchor()):v.leg->target();
            Waypoint gps_aim{};
            if(v.gps || v.custom) {
                bearing=v.custom?v.custom:v.leg->target();
                if(bearing && (bearing->realm!=Realm::normal || bearing->realm_index!=0)) bearing=nullptr;
                if(bearing && v.plan && !v.plan->path.empty()) {
                    const auto aim=v.plan->teleport?v.plan->anchor:v.aim;
                    gps_aim=*bearing;gps_aim.x=aim.x;gps_aim.y=aim.y;bearing=&gps_aim;
                }
            }
            if(bearing && bearing->layer==v.pose.layer) {
                const auto aim=offset(*bearing);
                const double d=std::hypot(aim.x,aim.y);
                if(d>r) {
                    auto tip=mini.edge(aim,6.),label=mini.edge(aim,33.);
                    const double x=aim.x/d,y=aim.y/d;
                    auto base=XY{tip.x-9*x,tip.y-9*y};
                    for(float w:{5.f,2.3f}) for(auto tail:{XY{base.x+5*y,base.y-5*x},XY{base.x-5*y,base.y+5*x}})
                        path.dc->DrawLine(pixel(tail),pixel(tip),path.color(w>3?0x102237:marker_tint),w);
                    auto p=pixel(label);
                    wchar_t line[30]{};
                    if(v.feedback.teleport || (v.gps && v.plan && v.plan->teleport)) std::swprintf(line,std::size(line),L"传送");
                    else {
                        const double m=std::hypot(bearing->x-v.pose.x,bearing->y-v.pose.y)/std::max(.01,v.ppm);
                        if(m>=1000) std::swprintf(line,std::size(line),L"%.1f km",m/1000.);
                        else std::swprintf(line,std::size(line),L"%.0f m",m);
                    }
                    const float half=float(std::wcslen(line))*3.25f+4.f;
                    const float left=std::clamp(p.x-half,0.f,std::max(0.f,path.w-2*half));
                    auto box=RectF(left,p.y-7,std::min(float(path.w),left+2*half),p.y+7);
                    path.pill(box,5,0x122234,.86f);
                    path.text(line,dev.badge.Get(),box,marker_tint);
                } else if(v.feedback.teleport || (v.gps && v.plan && v.plan->teleport)) {
                    draw_map_pin(dev,path,pixel(aim),Kind::other,R::teleport,8*dpi);
                }
            }
            if(std::isfinite(v.pose.heading)) {
                double h=(v.pose.heading-v.pose.rotation)*std::numbers::pi/180.;
                path.dc->DrawLine(pixel({std::sin(h)*11,-std::cos(h)*11}),
                    pixel({std::sin(h)*26,-std::cos(h)*26}),path.color(0xffffff,.93f),2);
            }
            if(std::isfinite(v.view_yaw) && v.view_confidence>=.45) {
                double h=(v.view_yaw-v.pose.rotation)*std::numbers::pi/180.;
                for(double d:{-.23,.23})
                    path.dc->DrawLine(pixel({std::sin(h)*18,-std::cos(h)*18}),
                        pixel({std::sin(h+d)*30,-std::cos(h+d)*30}),path.color(0x84e4fd,.92f),2);
            }
            if(itto) {
                // Extra transparent margin keeps both curved tips outside the map circle.
                for(float side:{-1.f,1.f})
                    horn(dev,path,center+side*extent*.57f,center-extent*.76f,extent*.019f,side);
            }
        }
        path.end();
    }
    // On camera ticks only the numeric distance and the arrow change.
    // All other strings and image resources are prepared at transitions.
    struct Words {
        std::wstring heading,remaining,ratio,item,status,notice,subline,reference,hint;
        hud::CategoryRows totals;
    } words;
    void refresh_words(const View &v) {
        const auto &session=*v.session;
        const auto &nav=session.navigation();
        const auto &part=session.part();
        words={};
        words.heading=(v.demo?L"演示 · ":L"")+part_label(part.number)+L"  "+
                      hud::short_title(wide(part.title));
        words.remaining=L"剩 "+std::to_wstring(nav.remaining())+L" 个";
        words.ratio=std::to_wstring(nav.completed())+L"/"+std::to_wstring(route.points.size());
        if(v.current<0) {
            words.item=nav.cleared()?complete_text(v.theme):nav.remaining()?
                L"还有跳过的目标":L"本段没有收集点";
        } else {
            auto &p=route.points[v.current];
            words.item=L"#"+std::to_wstring(v.current+1)+L"  "+std::wstring(kind_title(kind_of(p.kind)));
            if(detail==Detail::point) {
                words.reference=words.item+(v.demo?L" · 合成参考图":L" · 实录参考图");
                words.hint=compact(p.hint.empty()?L"请核对附近的目标。":wide(p.hint),29);
            } else if(detail==Detail::teleport) {
                words.reference=L"传送至："+compact(wide(v.leg->anchor()->label),14);
            }
        }
        words.totals=hud::CategoryRows(nav);
        if(nav.cleared()) {
            words.status=session.next_unfinished()>=0?L"本 P 已清完！F7 前往下一集":L"可用分集都已清完！";
        } else if(nav.index()<0 && nav.skipped()) words.status=L"F8 查看跳过的目标";
        else if(v.proposal>=0) {
            auto &next=session.series().parts[v.proposal];
            words.status=L"附近有未清的 "+part_label(next.number)+L" · F7 换集";
        } else if(v.current>=0 && route.points[v.current].realm==Realm::shadow_realm) {
            words.status=L"当前目标"+realm_label(route.points[v.current]);
        } else if(v.auto_mark)
            words.status=(v.mode==AutoMarkMode::core?std::wstring(L"核心三类"):std::wstring(L"全部·试验"))+
                (v.auto_armed?L" · 近点采样中":L" · 待机，未采样");
        else if(v.leg->direction_only() && v.leg->path().size()>1 && detail!=Detail::teleport)
            words.status=L"此段缺少相邻实录 · 仅指方向";
        if(v.custom) words.status=v.custom_part>=0?L"路线点仅导航 · F9 结束":v.session->official_state(v.custom->id)==1?L"已收集 · 仅导航 · F9 结束":L"自由导航 · F9 标记此官方点";
        if(v.pose.status==GT_LOST && !v.demo && v.guide!=GuideHealth::world && !nav.cleared())
            words.status=compact(guide_words(v.guide).tip,19);
        if(v.feedback.cue==Cue::auto_marked) {
            words.notice=L"✓ 自动识别已收集 #"+std::to_wstring(v.feedback.ordinal);
            words.subline=L"4 秒内按 Alt+Z 撤销";
        } else if(v.feedback.cue==Cue::marked || v.feedback.cue==Cue::skipped) {
            words.notice=part_label(v.cue_part)+(v.feedback.cue==Cue::marked?L" 已标记 #":L" 已跳过 #")+
                         std::to_wstring(v.feedback.ordinal)+L" · 剩 "+std::to_wstring(v.cue_remaining)+L" 个";
            words.subline=nav.cleared()?L"Alt+Z 撤销 · "+words.status:L"4 秒内按 Alt+Z 撤销";
        } else if(v.feedback.cue!=Cue::none) {
            words.notice=cue_text(v.theme,v.feedback).data();
        }
    }
    static const wchar_t *relative_turn(const View &v) {
        if(v.plan && !v.plan->teleport && !v.plan->path.empty() && v.remaining_m<=6.) return L"接近目标";
        if(v.pose.status!=GT_LOCAL && v.pose.status!=GT_GLOBAL) return L"等待定位";
        auto ref=std::isfinite(v.view_yaw) && v.view_confidence>=.45?v.view_yaw:
                 v.pose.heading;
        double dx=v.aim.x-v.pose.x,dy=v.aim.y-v.pose.y;
        if(!std::isfinite(ref) || std::hypot(dx,dy)<.01) return L"看地图方向";
        static constexpr const wchar_t *labels[]{L"直行",L"左前方",L"右前方",L"左转",L"右转",L"掉头",L"到达目标"};
        auto turn=nav_turn(std::atan2(dx,-dy)*180./std::numbers::pi-ref);
        return labels[static_cast<int>(turn)];
    }
    static std::wstring terrain_caption(const View &v) {
        if(!v.plan) return L"正在核对攻略主实录";
        if(v.plan->source==TrailSource::estimated) return L"地形估算（可能遇崖）";
        if(v.plan->path.empty()) return L"无相连实录 · 仅方向";
        if(v.plan->teleport) return L"传送至 "+compact(wide(v.plan->anchor_label),8);
        if(v.first_edge>0 && v.first_edge<=v.plan->provenance.size()) {
            switch(v.plan->provenance[v.first_edge-1]) {
            case TrailKind::lead: return L"接入实录 · 短接近提示";
            case TrailKind::tail: {
                const auto b=v.plan->path[v.first_edge];
                auto m=std::hypot(b.x-v.first_point.x,b.y-v.first_point.y)/v.ppm;
                return L"末段无实录 · 直线约 "+std::to_wstring(int(std::lround(m)))+L" m";
            }
            case TrailKind::anchor: return L"锚点接入 · 步行未核";
            case TrailKind::junction: return L"邻近换段 · 步行未核";
            case TrailKind::reverse: return L"反走实录 · 逆向未核";
            default: break;
            }
        }
        constexpr const wchar_t *turns[]{L"直行",L"稍左转",L"稍右转",L"左转",L"右转",L"掉头",L"到达目标"};
        auto n=std::to_wstring(int(std::lround(v.turn.meters)));
        std::wstring text=relative_turn(v);
        if(v.turn.turn!=NavTurn::straight && v.turn.turn!=NavTurn::arrive)
            text+=L" · "+n+L" m 后"+turns[std::clamp(int(v.turn.turn),0,6)];
        return text;
    }
    void draw_compass(const View &v,Target t) {
        const bool itto=v.theme==Theme::itto;
        const UINT accent=itto?0xe6c073:paint::neutral,base=itto?0x18151f:0x101e2b;
        auto &l=compass;
        l.begin();
        l.dc->SetTransform(D2D1::Matrix3x2F::Scale(l.w/float(hud::strip_width),l.h/float(v.edit_mode?80:hud::strip_height)));
        l.glass_panel(RectF(6,1,698,42),20,!itto);
        if(itto) {
            l.dc->FillEllipse(D2D1::Ellipse(Point2F(26,23),18,18),l.color(0x3e282f));
            portrait(dev,l,26,24,41,ushi_mood(v.feedback,v.sleeping,v.session->navigation().cleared()),.80f);
        }
        if(!v.demo && v.guide!=GuideHealth::minimap && v.guide!=GuideHealth::world) {
            const float x=itto?50.f:18.f;
            l.text(v.status_tip,dev.label.Get(),RectF(x,1,695,26),v.amber?0xffc36c:0xffe3a9);
            auto line=v.telemetry;
            std::replace(line.begin(),line.end(),L'\n',L' ');
            l.text(line+L" · 按 Alt 可点自动校准",dev.tiny.Get(),RectF(x,24,695,46),0xe2edf6);
        } else if(v.gps || v.custom) {
            auto title=v.custom?L"自由 · "+compact(wide(v.custom->label),7):words.item;
            l.text(title,dev.label.Get(),RectF(itto?50.f:20.f,3,200,43),0xa9fff6);
            l.text(terrain_caption(v),dev.small.Get(),RectF(201,3,422,43),0xeaffff);
            if(v.plan && !v.plan->path.empty()) {
                const auto m=std::to_wstring(int(std::lround(v.remaining_m)));
                l.text((v.plan->teleport?L"落地后 ":v.plan->source==TrailSource::recorded?L"沿线 ":L"估算 ")+m+L" m",dev.label.Get(),RectF(424,3,572,43),0xffe3ad);
            } else if(const auto *goal=v.custom?v.custom:v.leg->target();goal && v.pose.status!=GT_LOST && goal->layer==v.pose.layer && goal->realm==Realm::normal && goal->realm_index==0 && v.ppm>0) {
                l.text(L"直线 "+std::to_wstring(int(std::lround(std::hypot(v.pose.x-goal->x,v.pose.y-goal->y)/v.ppm)))+L" m",dev.small.Get(),RectF(429,3,575,43),0xffe6ba);
            }
            // Bearing glyph only, never a line joining an untraced gap.
            const auto *g=v.custom?v.custom:v.leg->target();
            if(g && v.pose.status!=GT_LOST && g->layer==v.pose.layer && g->realm==Realm::normal && !g->realm_index) {
                const NavXY q=!v.plan || v.plan->path.empty()?NavXY{g->x,g->y}:v.plan->teleport?v.plan->anchor:v.aim;
                const double ref=std::isfinite(v.view_yaw) && v.view_confidence>=.45?v.view_yaw:v.pose.heading;
                if(std::isfinite(ref) && std::hypot(q.x-v.pose.x,q.y-v.pose.y)>.01) {
                    const double a=std::atan2(q.y-v.pose.y,q.x-v.pose.x)-ref*std::numbers::pi/180.;
                    auto arrow=[&](double off,double len){return Point2F(594+float(len*std::cos(a+off)),23+float(len*std::sin(a+off)));};
                    l.dc->DrawLine(arrow(0,-8),arrow(0,10),l.color(0xffdda3),2.3f);
                    for(double d:{-.95,.95}) l.dc->DrawLine(arrow(0,10),arrow(d,6),l.color(0xffdda3),2.3f);
                }
            }
            l.text(words.ratio,dev.small.Get(),RectF(627,3,697,43),0xfff5e9);
        } else {
        l.text(words.heading,dev.label.Get(),RectF(itto?50.f:20.f,3,218,43),0xfff5e9);
        l.pill(RectF(217,13,218,33),.5f,0xffffff,.22f);
        auto item_tint=v.current>=0?hud::tone(kind_of(route.points[v.current].kind)):accent;
        if(v.current>=0) map_icon(dev,l,Point2F(233,23),kind_of(route.points[v.current].kind),18);
        l.text(words.item,dev.label.Get(),RectF(v.current>=0?247.f:229.f,3,v.current>=0?340.f:432.f,43),item_tint);
        if(v.current>=0) {
            const auto &p=route.points[v.current];
            wchar_t detail_text[48]{};
            if(v.sleeping) std::swprintf(detail_text,std::size(detail_text),L"等待小地图");
            else if(v.pose.status==GT_LOST) std::swprintf(detail_text,std::size(detail_text),L"%ls",guide_words(v.guide).compact);
            else if(t.index<0) std::swprintf(detail_text,std::size(detail_text),L"目标在另一层");
            else {
                bool camera=std::isfinite(v.view_yaw) && v.view_confidence>=.45;
                double ref=camera?v.view_yaw:v.pose.rotation;
                double angle=std::atan2(p.y-v.pose.y,p.x-v.pose.x)-ref*std::numbers::pi/180.;
                auto vec=[&](double a,double len) {
                    return Point2F(410.f+float(std::cos(a)*len),23.f+float(std::sin(a)*len));
                };
                auto tip=vec(angle,9);
                l.dc->DrawLine(vec(angle,-8),tip,l.color(accent),2.5f);
                for(double d:{-1.1,1.1}) l.dc->DrawLine(tip,vec(angle+d,5.5),l.color(accent),2.5f);
                if(t.distance>=1000.)
                    std::swprintf(detail_text,std::size(detail_text),L"%.1f km",t.distance/1000.);
                else std::swprintf(detail_text,std::size(detail_text),L"%.1f m",t.distance);
            }
            l.text(detail_text,dev.small.Get(),RectF(337,3,t.index<0?428.f:399.f,43),0xfff7ed);
        }
        auto remaining=D2D1::RoundedRect(RectF(433,8,539,38),15,15);
        l.dc->FillRoundedRectangle(remaining,l.color(itto?0xe8453c:accent,.14f));
        l.dc->DrawRoundedRectangle(remaining,l.color(itto?0xff6656:accent,.97f),1.5f);
        l.text(words.remaining,dev.title.Get(),RectF(447,3,536,43),itto?0xff9987:accent);
        l.meter(555,20,58,6,v.completed,int(route.points.size()),accent);
        if(itto) {
            float at=555+58.f*v.completed/std::max(1,int(route.points.size()));
            l.dc->FillEllipse(D2D1::Ellipse(Point2F(at,23),10,10),l.color(base));
            if(!sticker(dev,l,Sprite::beetle,at,23,23)) beetle(dev,l,at,23,.87f,accent);
        }
        l.text(words.ratio,dev.small.Get(),RectF(627,3,697,43),0xfff5e9);
        }
        if(v.near_mark){
            l.pill(RectF(430,5,613,41),14,0x1c4d3f,.98f);
            l.text(L"附近点位 · Alt+E 标记",dev.small.Get(),RectF(438,6,611,40),0x99ffbc);
        }
        strip_ui.clear();
        if(v.edit_mode) {
            strip_ui=strip_buttons(controls(v));
            for(auto &b:strip_ui) {
                if(v.custom && b.action.kind==HudActionKind::skip) b.enabled=false;
                if(b.action.kind==HudActionKind::cycle_auto_mark)
                    b.label+=v.mode==AutoMarkMode::off?L"：关":v.auto_armed?L"：采样中":L"：待机";
                chip(l,b);
            }
        }
        l.end();
    }
    void draw_overview(const View &v) {
        const auto &s=*v.session;
        const auto &parts=s.series().parts;
        const auto &nav=s.navigation();
        const hud::Board groups(s);board_ui.clear();
        const int group_start=v.part_page<0?groups.start:31*std::clamp(v.part_page,0,(int(parts.size())-1)/31);
        auto c=controls(v);c.part_prev=group_start>0;c.part_next=group_start+31<int(parts.size());
        auto &l=board;
        const bool itto=v.theme==Theme::itto;
        const UINT accent=itto?0xe6c073:paint::neutral;
        const UINT strong=itto?0xff725a:paint::neutral;
        l.begin();
        l.dc->SetTransform(D2D1::Matrix3x2F::Scale(l.w/1060.f,l.h/774.f));
        l.glass_panel(RectF(6,2,1054,762),21,!itto);
        l.dc->DrawLine(Point2F(18,62),Point2F(1042,62),l.color(accent,.38f),1.f);
        l.pill(RectF(13,65,389,711),16,0xffffff,.046f);
        l.pill(RectF(397,65,1047,711),16,0x050712,.27f);
        if(itto && !sticker(dev,l,Sprite::hero,39,33,58)) ushi(dev,l,39,34,1.22f,ushi_mood(v.feedback,false,nav.cleared()));
        l.text(itto?L"荒泷派 · 全收集手账":L"全收集 · 分集总览",dev.title.Get(),
               RectF(itto?72.f:22.f,9,269,57),accent);
        l.text(v.demo?L"合成演示":L"分集进度",dev.small.Get(),RectF(299,9,388,57),0xe7dfeb);
        l.text(part_label(s.part().number)+L"  "+compact(wide(s.part().title),15),
               dev.title.Get(),RectF(414,9,784,57));
        l.text(count_label(nav),dev.title.Get(),RectF(794,9,1040,57),accent);
        // Ordered status groups: checked, started (including skips), not
        // started, missing/unavailable. The full 31-P catalog fits at once.
        const std::array<UINT,4> tones{0x81eac0,strong,0xddd4ee,0xb4adba};
        const std::array<const wchar_t*,4> names{L"已清完",L"进行中",L"待开始",L"未就绪"};
        for(int g=0;g<4;++g) {
            float x=20.f+91.2f*g;
            l.pill(RectF(x,75,x+87,102),13,tones[g],.12f);
            if(g==0) {
                l.dc->DrawLine(Point2F(x+7,88),Point2F(x+11,92),l.color(tones[g]),1.9f);
                l.dc->DrawLine(Point2F(x+11,92),Point2F(x+17,84),l.color(tones[g]),1.9f);
            } else if(g==1 && itto) {
                LocalTransform local(l,x+12,89,.83f);
                l.dc->FillGeometry(dev.seals.flame.Get(),l.color(tones[g]));
            } else l.dc->FillEllipse(D2D1::Ellipse(Point2F(x+12,89),3,3),l.color(tones[g]));
            l.text(std::wstring(names[g])+L" "+std::to_wstring(groups.totals[g]),
                   dev.small.Get(),RectF(x+21,75,x+87,102),tones[g]);
        }
        int nrows=std::min(31,int(parts.size())-group_start);
        float step=std::min(34.f,589.f/std::max(1,nrows));
        for(int row=0;row<nrows;++row) {
            int i=groups.order[row+group_start];
            float center=111.f+step*(row+.5f);
            auto n=s.at(i);
            const auto &p=parts[i];
            bool here=i==s.current();
            auto g=hud::stage(n);
            UINT tint=tones[std::size_t(g)];
            auto pick=board_part(row,nrows,i,here,n!=nullptr);
            board_ui.push_back(pick);
            if(here || (pick.enabled && pick.action==hover)) {
                l.pill(RectF(19,center-step*.49f,383,center+step*.49f),7,accent,.14f);
                l.pill(RectF(19,center-7,22,center+7),1.5f,accent);
            }
            l.text(part_label(p.number)+L"  "+compact(wide(p.title),7),dev.small.Get(),
                   RectF(28,center-10,179,center+10),here?accent:n?0xfcf8f3:0xbeb7c3);
            if(g==hud::Stage::unavailable) {
                l.text(part_status(n,p.metadata_only()),dev.small.Get(),RectF(272,center-10,379,center+10),tint);
                continue;
            }
            int rate=completion_rate(*n);
            l.meter(181,center-2.5f,53,5,n->completed(),n->completed()+n->remaining(),tint);
            l.pill(RectF(241,center-8,304,center+8),8,tint,.13f);
            if(itto && !sticker(dev,l,Sprite::beetle,251,center,16)) beetle(dev,l,251,center,.69f,tint);
            l.text(std::to_wstring(rate)+L"%",dev.small.Get(),
                   RectF(itto?261.f:253.f,center-10,304,center+10),tint);
            auto label=g==hud::Stage::cleared?std::wstring(L"已清完"):
                       g==hud::Stage::new_part?std::wstring(L"待开始"):L"剩 "+std::to_wstring(n->remaining());
            l.text(label,dev.small.Get(),RectF(311,center-10,380,center+10),tint);
        }
        // Category badges separate unmarked and skipped. Skipped targets stay
        // in the pending list and do not contribute to the completion rate.
        l.text(L"待收集 / 跳过",dev.small.Get(),RectF(417,71,532,98),accent);
        int slot=1;
        for(std::size_t k=1;k<kind_names.size();++k) if(nav.counts()[k]) {
            float x=408.f+(slot%5)*126.f,y=72.f+(slot/5)*27.f;
            UINT tint=hud::tone(Kind(k));
            l.pill(RectF(x,y,x+121,y+23),9,tint,.11f);
            map_icon(dev,l,Point2F(x+12,y+11.5f),Kind(k),17);
            l.text(category_label(nav,k),dev.tiny.Get(),RectF(x+24,y,x+120,y+23),tint);
            ++slot;
        }
        auto &pending=nav.pending();
        int n=int(pending.size());
        int pos=int(std::lower_bound(pending.begin(),pending.end(),v.current)-pending.begin());
        int start=12*(v.item_page<0?pos/12:std::clamp(v.item_page,0,std::max(0,n-1)/12));
        c.item_prev=start>0;c.item_next=start+12<n;
        if(!n) {
            if(itto) {
                if(nav.cleared()) {
                    // Shared char-art never intercepts clicks or expands any ink region.
                    if(!sticker(dev,l,Sprite::hero,701,303,140)) ushi(dev,l,701,310,2.6f,UshiMood::celebrate);
                    portrait(dev,l,781,339,61,UshiMood::celebrate,1.3f);
                }
                else beetle(dev,l,721,330,3.4f,accent);
            }
            l.text(nav.cleared()?finish_message(v.theme,s.next_unfinished()>=0):L"本段无收集点",
                   dev.title.Get(),RectF(nav.cleared()?512.f:668.f,379,1020,427),accent);
        }
        for(int row=0;row<12 && start+row<n;++row) {
            auto i=pending[start+row];
            const auto &p=route.points[i];
            float y=130.f+row*47.5f;
            bool selected=i==v.current,skipped=nav.state(i)==2;
            auto kind=kind_of(p.kind);auto tint=hud::tone(kind);
            auto row_hit=board_item(row,s.current(),i,selected,false)[0];
            row_hit.w=628;board_ui.push_back(row_hit);
            if(row_hit.action==hover) l.pill(RectF(406,y,1034,y+44),10,accent,.22f);
            l.pill(RectF(406,y,1034,y+44),10,selected?strong:0xffffff,selected?.21f:.042f);
            if(selected) l.pill(RectF(407,y+6,411,y+38),2,accent);
            l.text(L"#"+std::to_wstring(i+1),dev.title.Get(),RectF(421,y,486,y+44),selected?accent:0xfffaff);
            l.pill(RectF(485,y+3,584,y+23),8,tint,.16f);
            map_icon(dev,l,Point2F(499,y+13),kind,19);
            l.text(kind_title(kind),dev.small.Get(),RectF(514,y+2,582,y+24),tint);
            std::wstring state=skipped?L"已跳过":L"待收集";
            state+=realm_label(p);
            if(p.seq) state+=L"  ·  已核对编号 "+std::to_wstring(p.seq);
            l.text(state,dev.small.Get(),RectF(597,y+1,923,y+24),skipped?0xffb18f:0xdcd4e1);
            if(selected) l.text(L"当前目标",dev.small.Get(),RectF(949,y+1,1026,y+24),accent);
            l.text(p.hint.empty()?L"暂时没有提示，请按路线检查此处。":compact(wide(p.hint),38),
                   dev.small.Get(),RectF(487,y+22,1025,y+43),0xf9f5f1);
        }
        if(n>12) {
            float height=std::max(10.f,570.f*12/n);
            float top=130.f+(570.f-height)*start/(n-12);
            l.pill(RectF(1038,top,1042,top+height),2,accent);
        }
        auto range=n?std::to_wstring(start+1)+L"–"+std::to_wstring(std::min(n,start+12))+L" / "+std::to_wstring(n):L"";
        auto footer=board_footer(c);
        for(auto &b:footer) {board_ui.push_back(b);chip(l,b);}
        if(!c.part_prev && !c.part_next) l.text(L"待收集 "+range,dev.small.Get(),RectF(24,718,385,758),accent);
        l.end();
    }
    void draw_card(const View &v) {
        const bool anchor=detail==Detail::teleport,point=detail==Detail::point;
        if((anchor || point) && (thumb_id!=v.current || loaded!=detail)) {
            thumb.Reset();thumb_id=v.current;loaded=detail;
            const auto &name=anchor?v.leg->anchor()->thumbnail:route.points[v.current].thumbnail;
            if(!name.empty() && dev.wic) {
                try {if(!decode(dev,card.dc.Get(),route.read_thumb(name),thumb)) thumb.Reset();}
                catch(const std::exception &) {thumb.Reset();}
            }
        }
        const bool itto=v.theme==Theme::itto;
        const UINT accent=itto?0xe6c073:paint::neutral;
        auto &l=card;
        l.begin();
        const float scale=hud::stack_transform(l.w,l.h,hud::stack_desired(v.edit_mode,v.alt_held));
        l.dc->SetTransform(D2D1::Matrix3x2F::Scale(scale,scale));
        const auto &session=*v.session;
        const auto &nav=session.navigation();
        const auto proposal=proposal_action(nav.cleared(),v.proposal,session.next_unfinished());
        const bool offer=v.edit_mode && proposal.kind!=HudActionKind::none;
        side_ui.clear();
        // One body, one measured layout. The buttons below are the very same
        // instances handed to the scoped-input region and hit resolver.
        auto buttons=v.edit_mode?nav_buttons(controls(v)):std::vector<ButtonRect>{};
        const bool has_ref=point || anchor;
        int kinds=0;for(size_t k=1;k<kind_names.size();++k)if(nav.counts()[k])++kinds;
        const bool tel=!v.telemetry.empty();
        const std::wstring_view full_status=v.demo?L"离线演示":std::wstring_view(v.status_tip);
        const bool extra_tip=!v.demo && (full_status.size()>9 || full_status!=guide_words(v.guide).title);
        const float header=27+(tel?32:0)+(extra_tip?38:0),nav_h=v.gps?42.f:0.f;
        float image_h=has_ref && thumb?108.f:0.f;
        float ref_h=has_ref?28+(thumb?image_h+5:20)+(point?34:23):
                           detail==Detail::remote?32.f:0.f;
        const float counts_h=kinds?14+23.f*((kinds+4)/5):0;
        const bool show_status=!words.status.empty() && !offer;
        const float note_h=!words.notice.empty()?(words.subline.empty()?27.f:44.f):show_status?27.f:0;
        float edit_h=buttons.empty()?0:buttons.back().y+buttons.back().h+4;
        const float total=14+header+nav_h+ref_h+counts_h+note_h+(offer?38:0)+edit_h;
        const float shrink=std::clamp(total-hud::stack_desired(v.edit_mode,v.alt_held)+9,0.f,std::max(0.f,image_h-64.f));
        image_h-=shrink;ref_h-=shrink;
        // Legacy edit bank above the panel; unchanged button coordinates
        // are both drawn here and used by the input-region builder.
        side_ui=std::move(buttons);
        for(const auto &b:side_ui)chip(l,b);
        l.glass_panel(RectF(5,edit_h+2,263,total-shrink-4),13,!itto);
        const auto rule=[&](float y){l.dc->DrawLine(Point2F(15,y),Point2F(253,y),l.color(accent,.28f),1);};
        const auto inset=[&](float t,float h,UINT rgb){
            l.pill(RectF(11,t+2,257,t+h-2),6,rgb,.15f);
            l.pill(RectF(12,t+7,14,t+h-7),1,rgb,.8f);
        };
        float y=edit_h+6;
        UINT status_color=v.amber?0xffbc73:(v.guide==GuideHealth::minimap || v.guide==GuideHealth::world)?0x95e8bb:accent;
        l.dc->FillEllipse(D2D1::Ellipse(Point2F(20,y+12),3.2f,3.2f),l.color(status_color));
        l.text(extra_tip?std::wstring_view(guide_words(v.guide).compact):full_status,dev.small.Get(),
               RectF(30,y,153,y+25),status_color);
        l.text(v.pinned?L"已固定 · Esc":L"Alt 操作 · F8",dev.right_tiny.Get(),
               RectF(157,y,252,y+25),0xdacbb9);
        if(extra_tip)l.text(full_status,dev.hint.Get(),RectF(16,y+27,254,y+65),0xe0d2ba);
        if(tel)l.text(v.telemetry,dev.tiny.Get(),RectF(16,y+header-32,254,y+header),0xaeb4bf);
        y+=header;rule(y);
        if(v.gps) {
            const bool tp=v.plan && v.plan->teleport && !v.plan->path.empty();
            const bool estimated=v.plan && v.plan->source==TrailSource::estimated;
            const UINT ink=estimated?0x70dce6:0xf0c887;
            l.text(terrain_caption(v),dev.small.Get(),RectF(14,y,254,y+22),ink);
            std::wstring sub;
            if(tp) {
                sub=(estimated?L"落地后估算 ":L"落地后沿线 ")+std::to_wstring(int(std::lround(v.plan->anchor_walk_m)))+L" m";
                if(v.plan->saved_m>0)sub+=L" · 约省 "+std::to_wstring(int(std::lround(v.plan->saved_m)))+L" m";
            } else if(v.plan && v.plan->suggestion)sub=L"参考锚点："+compact(wide(v.plan->anchor_label),9)+L" · 步行未核";
            else if(v.plan && v.plan->source==TrailSource::bearing)sub=L"未验证可步行，不绘制路线";
            else sub=estimated?L"青色虚线为估算，不是实录":L"红金实线是实录，虚线未经实走确认";
            l.text(sub,dev.tiny.Get(),RectF(14,y+21,255,y+41),0xe0d4c4);y+=nav_h;
        }
        if(has_ref) {
            const UINT ink=anchor?0x9af5ed:accent;
            map_icon(dev,l,Point2F(24,y+14),anchor?Kind::other:kind_of(route.points[v.current].kind),20,1.f,anchor);
            l.text(anchor?L"下一步需传送":words.reference,dev.label.Get(),RectF(40,y,255,y+28),ink);
            float top=y+28;
            if(thumb) {
                const auto dst=RectF(134-image_h*8/9,top,134+image_h*8/9,top+image_h);
                l.dc->DrawBitmap(thumb.Get(),&dst,1.f,D2D1_INTERPOLATION_MODE_LINEAR,nullptr,nullptr);
                l.dc->DrawRectangle(dst,l.color(accent,.65f),1);top+=image_h+5;
            } else {
                l.text(point && route.points[v.current].thumbnail.empty()?L"本点未附参考图":L"参考图未能显示",
                    dev.tiny.Get(),RectF(15,top,254,top+20),0xc3b4aa);top+=20;
            }
            l.text(anchor?words.reference:words.hint,anchor?dev.small.Get():dev.hint.Get(),
                   RectF(15,top,254,y+ref_h),0xfff3df);y+=ref_h;
        } else if(detail==Detail::remote) {
            l.text(L"目标较远或跨段 · 未附传送图",dev.small.Get(),RectF(15,y+2,254,y+30),0xc9ffff);y+=ref_h;
        }
        if(kinds) {
            rule(y);l.text(L"本集待收集",dev.tiny.Get(),RectF(16,y+1,250,y+16),0xc6bcae);
            int n=0;for(size_t k=1;k<kind_names.size();++k)if(nav.counts()[k]){
                const float x=16+47.f*(n%5),top=y+14+23.f*(n/5);
                map_icon(dev,l,Point2F(x+8,top+11),Kind(k),16);
                l.text(std::to_wstring(nav.counts()[k]),dev.tiny.Get(),RectF(x+17,top,x+47,top+22),0xffedcc);++n;
            }
            y+=counts_h;
        }
        if(note_h){
            inset(y,note_h,accent);
            l.text(words.notice.empty()?words.status:words.notice,dev.tiny.Get(),RectF(19,y+2,251,y+25),accent);
            if(!words.notice.empty() && !words.subline.empty())
                l.text(words.subline,dev.tiny.Get(),RectF(19,y+23,251,y+42),0xe1d5c8);
            y+=note_h;
        }
        if(offer){
            const auto dest=part_label(session.series().parts.at(proposal.part).number);
            side_ui.push_back({12,y+2,244,32,proposal,(proposal.kind==HudActionKind::accept_proposal?L"附近有未清 ":L"本集已清完 · 下一集 ")+dest+L" ▶"});
            chip(l,side_ui.back());y+=38;
        }
        l.end();
    }
    void show(const View &v) {
        POINT p{}; RECT rc{};
        if(!ClientToScreen(v.game,&p) || !GetClientRect(v.game,&rc)) {hide();return;}
        auto mon=MonitorFromWindow(v.game,MONITOR_DEFAULTTONEAREST);
        if(!v.session || !v.leg || !v.markers) throw std::runtime_error("missing route session");
        if(rc.right<1 || rc.bottom<1) {hide();return;}
        if(dev.display!=mon || !dev.d3d || FAILED(dev.d3d->GetDeviceRemovedReason())) {
            release();dev.init(mon);prepare_badges(v.session->series());
        }
        // Before any shown/early-return path (world/HUD/board/calibration),
        // include hidden cached HWNDs too so switching modes cannot resurrect
        // an old WDA_NONE. New HWNDs are checked by place() before publication.
        const bool exclude=!v.allow_capture || v.backend!=Backend::wgc;
        for(auto *l:{&board,&world,&compass,&path,&card}) {
            if(l->require_exclusion!=exclude) dirty=true;
            if(!l->policy(exclude)) {hide();return;}
        }
        prepare_map_icons(dev); // shared category art in both themes
        if(v.theme==Theme::itto) prepare_sprites(dev);
        ink_theme=v.theme;
        const int op=(v.edit_mode || v.overview || v.world.valid())?std::max(v.opacity,92):v.opacity;
        const BYTE alpha=BYTE((op*255+50)/100);
        for(auto *l:{&board,&world,&compass,&path,&card}) l->opacity=alpha;
        // The moving map and minimap honor the full 60–100% player setting.
        world.opacity=path.opacity=BYTE((std::clamp(v.opacity,60,100)*255+50)/100);
        dirty=dirty || last.capture_preference!=v.capture_preference || last.show_part_chain!=v.show_part_chain || last.pin_pass!=v.pin_pass || last.hud_scale!=v.hud_scale || last.opacity!=v.opacity ||
              last.collapsed!=v.collapsed || last.near_mark!=v.near_mark;
        float dpi=v.demo?1.f:std::clamp(GetDpiForWindow(v.game)/96.f,1.f,2.5f);dpi*=v.hud_scale/100.f;
        const bool nav_changed=last.custom!=v.custom || last.gps!=v.gps || last.plan!=v.plan ||
            last.navigation_mode!=v.navigation_mode || last.can_nearest!=v.can_nearest;
        const bool scope_changed=nav_changed || last.pinned!=v.pinned || last.edit_mode!=v.edit_mode || last.marker_filter!=v.marker_filter || last.show_other_parts_markers!=v.show_other_parts_markers ||
                                 last.show_official_pins!=v.show_official_pins || last.hide_completed!=v.hide_completed;
        if(!v.overview && !v.calibrating && v.world.valid() && v.world.width==rc.right &&
           v.world.height==rc.bottom && std::uint64_t(rc.right)*rc.bottom<=18'000'000) {
            path.hide();compass.hide();card.hide();board.hide();
            bool changed=world.place(dev,p.x,p.y,rc.right,rc.bottom);
            if(!world.excluded && (v.backend==Backend::dxgi || v.backend==Backend::gdi)) {
                // Do not feed our own full-client ink back into screen-based
                // registration when the OS cannot exclude the overlay HWND.
                world.hide();
                last=v;dirty=true;return;
            }
            const auto *focus=v.custom?v.custom:v.leg->target();
            const bool pulse=focus && focus->layer==v.world.layer && v.phase/2!=last.phase/2 &&
                v.world.contains(v.world.sx(focus->x),v.world.sy(focus->y));
            if(changed || dirty || drawer_motion_start || pulse || !same_projection(last.world,v.world) || last.revision!=v.revision ||
               last.current!=v.current || last.theme!=v.theme || last.feedback!=v.feedback ||
               scope_changed || last.telemetry!=v.telemetry || last.status_tip!=v.status_tip || last.undo!=v.undo || last.mode!=v.mode) draw_world(v);
            last=v;dirty=false;return;
        }
        world.hide();
        if(world.window && (v.pose.status==GT_LOCAL || v.pose.status==GT_GLOBAL)) world.reset();
        if(v.overview) {
            path.hide();compass.hide();card.hide();
            float scale=std::min({dpi,(rc.right-24)/1060.f,(rc.bottom-24)/774.f});
            int w=std::max(1,int(1060*scale)),h=std::max(1,int(774*scale));
            bool resized=board.place(dev,p.x+(rc.right-w)/2,p.y+(rc.bottom-h)/2,w,h);
            if(resized || dirty || !last.overview || last.world.valid() || last.part_page!=v.part_page || last.item_page!=v.item_page || last.revision!=v.revision || last.theme!=v.theme) {
                draw_overview(v);
            }
            last=v;dirty=false;return;
        }
        board.hide();
        if(v.collapsed) {
            path.hide();card.hide();off();
            const int w=std::min(int(rc.right),int(284*dpi)),h=std::min(int(rc.bottom),int(32*dpi));
            bool resized=compass.place(dev,p.x+(rc.right-w)/2,p.y+8,w,h);
            if(!compass.excluded && (v.backend==Backend::dxgi || v.backend==Backend::gdi)){compass.hide();last=v;dirty=true;return;}
            if(dirty || resized || !last.collapsed){compass.begin();compass.dc->SetTransform(D2D1::Matrix3x2F::Scale(w/284.f,h/32.f));
                compass.pill(RectF(1,1,283,31),12,v.theme==Theme::itto?0x18151f:0x101e2b,.93f);compass.text(L"荒泷派 · 菜单/过场中 · 按 Alt 展开",dev.small.Get(),RectF(10,1,281,31));compass.end();}
            last=v;dirty=false;return;
        }
        auto &a=v.layout.map;
        int pad=(!v.calibrating && v.theme==Theme::itto)?std::max(6,a.w/10):0;
        bool path_changed=path.place(dev,p.x+a.x-pad,p.y+a.y-pad,a.w+2*pad,a.h+2*pad);
        if(v.calibrating) {
            auto b=v.layout.prompt,c=v.layout.loot;
            bool cb=compass.place(dev,p.x+b.x,p.y+b.y,b.w,b.h);
            bool cc=card.place(dev,p.x+c.x,p.y+c.y,c.w,c.h);
            if(dirty || !last.calibrating || path_changed || cb || cc) {
                path.calibrate(dev,L"小地图");
                compass.calibrate(dev,L"交互提示");
                card.calibrate(dev,L"拾取提示");
            }
            last=v;dirty=false; thumb_id=-1;thumb.Reset();return;
        }
        auto bar=hud::strip_box(rc.right,rc.bottom,dpi,a);
        if(v.edit_mode) bar.h=std::min(int(rc.bottom)-bar.y,std::max(1,int(std::lround(bar.h*80./46.))));
        auto side=hud::stack_box(rc.right,rc.bottom,dpi,a,bar,hud::stack_desired(v.edit_mode,v.alt_held));
        bool compass_changed=compass.place(dev,p.x+bar.x,p.y+bar.y,bar.w,bar.h);
        bool card_changed=card.place(dev,p.x+side.x,p.y+side.y,side.w,side.h);
        // Compatibility fallback cannot safely capture behind a helper HWND
        // whose pixel exclusion is unverified. Leave that HWND unshown;
        // diagnostics remain in the tray rather than rasterizing stale ink.
        if((v.backend==Backend::dxgi || v.backend==Backend::gdi) &&
           (!path.excluded || !compass.excluded || !card.excluded)) {
            path.hide();compass.hide();card.hide();last=v;dirty=true;return;
        }
        auto t=target_for(route,v.current,v.pose,v.ppm);
        const Detail next=v.custom || v.current<0?Detail::none:
            v.feedback.teleport?(v.leg->anchor()?Detail::teleport:Detail::remote):
            point_reference(t)?Detail::point:Detail::none;
        bool changed_detail=detail!=next;
        detail=next;
        bool moved=last.pose.status!=v.pose.status || last.pose.layer!=v.pose.layer ||
            std::abs(last.pose.x-v.pose.x)>=.1 || std::abs(last.pose.y-v.pose.y)>=.1 ||
            std::abs(last.pose.scale-v.pose.scale)>1e-6 || std::abs(last.pose.rotation-v.pose.rotation)>.25 ||
            std::isfinite(last.pose.heading)!=std::isfinite(v.pose.heading) ||
            std::abs(last.pose.heading-v.pose.heading)>.5;
        bool cone=std::isfinite(v.view_yaw) && v.view_confidence>=.45;
        bool old_cone=std::isfinite(last.view_yaw) && last.view_confidence>=.45;
        moved=moved || cone!=old_cone || (cone && std::abs(last.view_yaw-v.view_yaw)>.5);
        bool common=dirty || last.calibrating || last.overview || last.world.valid() || last.revision!=v.revision || last.current!=v.current || last.theme!=v.theme;
        bool pulse=v.phase!=last.phase && (v.custom?
            (v.pose.layer==v.custom->layer && std::hypot(v.pose.x-v.custom->x,v.pose.y-v.custom->y)<=109.2*v.pose.scale):
            (t.index>=0 && t.distance*v.ppm<=109.2*v.pose.scale));
        bool path_dirty=path_changed || common || moved || pulse || scope_changed ||
                        last.feedback.teleport!=v.feedback.teleport;
        bool words_dirty=common || last.sound_cue!=v.sound_cue || last.alt_held!=v.alt_held || last.telemetry!=v.telemetry || last.status_tip!=v.status_tip || scope_changed || last.auto_armed!=v.auto_armed || changed_detail || v.guide!=last.guide || v.undo!=last.undo ||
                         v.auto_mark!=last.auto_mark || v.mode!=last.mode ||
                         v.feedback!=last.feedback || v.completed!=last.completed ||
                         v.skipped!=last.skipped || v.proposal!=last.proposal ||
                         v.cue_part!=last.cue_part || v.cue_remaining!=last.cue_remaining;
        bool compass_dirty=compass_changed || words_dirty || moved || v.sleeping!=last.sleeping;
        bool card_dirty=card_changed || words_dirty || (v.gps && v.plan && !v.plan->teleport && moved &&
            (!last.plan || last.plan!=v.plan || std::wstring_view(relative_turn(last))!=relative_turn(v) || last.turn.turn!=v.turn.turn ||
            std::lround(last.turn.meters)!=std::lround(v.turn.meters)));
        if(words_dirty) refresh_words(v);
        if(path_dirty) draw_path(v);
        if(compass_dirty) draw_compass(v,t);
        if(card_dirty) draw_card(v);
        if(path_dirty || compass_dirty || card_dirty) last=v;
        dirty=false;
    }
};
Overlay::Overlay(const Route &r):impl_(std::make_unique<Impl>(r)){}
Overlay::~Overlay()=default;
void Overlay::hide(){impl_->hide();}
void Overlay::release(){impl_->release();}
std::optional<HudClick> Overlay::take_click(){return impl_->take_click();}
bool Overlay::finishing() const {return impl_->finishing();}
void Overlay::inspect(const HudClick &c,int layer) {
    impl_->selected=SelectedPin{c.action.part,c.action.index,layer,c.official_pin,c.pin_x,c.pin_y};
    impl_->dirty=true;
}
void Overlay::dismiss_spot(){impl_->selected.reset();impl_->dirty=true;}
void Overlay::toggle_drawer(){
    impl_->drawer_collapsed=!impl_->drawer_collapsed;impl_->drawer_motion_start=GetTickCount64();impl_->dirty=true;
}
OverlayDiag Overlay::diagnostics() const {
    return {impl_->path.shown,impl_->compass.shown,impl_->card.shown,impl_->world.shown,impl_->diag.ok,impl_->diag.drop};
}
void Overlay::show(const View &v){
    if(v.alt_held) impl_->released_at.reset();
    auto &last=impl_->last;
    const auto now=GetTickCount64();
    if(v.game!=last.game || v.overview || v.calibrating) impl_->pin_motion={};
    impl_->pin_motion.observe(v.measured_world,v.world,now);
    const bool ready=world_pins_interactive(!v.overview && !v.calibrating &&
        WorldPinMotion::same_space(v.measured_world,v.world),v.pin_pass,v.world_held,false,now,impl_->pin_motion.until);
    if(ready!=impl_->pins_ready) {
        impl_->dirty=true;
        // A pending pin action cannot survive a motion interval; sidebar
        // presses retain their original down identity and up checks.
        if(!ready){
            if(impl_->down && impl_->down->click.projected){impl_->down.reset();++impl_->diag.drop;}
            if(impl_->up && impl_->up->click.projected){impl_->up.reset();++impl_->diag.drop;}
        }
        impl_->pins_ready=ready;
    }
    if(impl_->selected && (!ready || v.escape || v.pin_pass || v.world_held || v.overview || !v.world.valid() ||
        !v.game || GetForegroundWindow()!=v.game || v.world.layer!=impl_->selected->layer ||
        last.revision!=v.revision || last.game!=v.game)) dismiss_spot();
    const bool changed=last.world_held!=v.world_held || last.custom!=v.custom || last.navigation_mode!=v.navigation_mode || last.revision!=v.revision || last.current!=v.current || last.game!=v.game ||
        last.pin_pass!=v.pin_pass || last.hud_scale!=v.hud_scale || last.layout!=v.layout || last.overview!=v.overview || (last.edit_mode!=v.edit_mode && !v.world.valid()) || last.marker_filter!=v.marker_filter ||
        last.show_official_pins!=v.show_official_pins || last.show_other_parts_markers!=v.show_other_parts_markers ||
        last.hide_completed!=v.hide_completed || last.sound_cue!=v.sound_cue || last.part_page!=v.part_page || last.item_page!=v.item_page || last.mode!=v.mode ||
        (last.world.valid()!=v.world.valid()) || (v.world.valid() && last.world.layer!=v.world.layer);
    POINT p{};HudAction over{};
    if(impl_->alive && GetCursorPos(&p))
        over=impl_->hit(p.x-impl_->game_x,p.y-impl_->game_y,Impl::Press::hover);
    if(over!=impl_->hover) {impl_->hover=over;impl_->dirty=true;}
    impl_->show(v);impl_->sync_input(v,changed);
}
} // namespace tg
