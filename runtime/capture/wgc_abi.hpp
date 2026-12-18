#pragma once
#include <windows.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>
#include <wrl/client.h>
#include <dxgi.h>
#include <d3d11.h>

// The MinGW SDK lacks several projected WGC interfaces. These are the public
// WinRT ABI methods used here, in metadata order; no private or game APIs.
// Reference: Microsoft Windows SDK, Windows.Graphics.Capture.winmd and
// https://github.com/microsoft/windows-rs/tree/master/crates/libs/windows/src/Windows/Graphics/Capture
extern "C" HRESULT WINAPI CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice *,IInspectable **);
namespace tg::wgc {
using Microsoft::WRL::ComPtr;
struct Size { INT32 width,height; };
struct Item : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING *)=0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(Size *)=0;
};
struct ItemFactory : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateForWindow(HWND,REFIID,void **)=0;
};
struct Session : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE StartCapture()=0;
};
// WinRT properties are represented in the ABI as get followed by put.
struct Session2 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_IsCursorCaptureEnabled(boolean *)=0;
    virtual HRESULT STDMETHODCALLTYPE put_IsCursorCaptureEnabled(boolean)=0;
};
struct Session3 : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_IsBorderRequired(boolean *)=0;
    virtual HRESULT STDMETHODCALLTYPE put_IsBorderRequired(boolean)=0;
};
static_assert(sizeof(boolean)==1);
struct Frame : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Surface(IInspectable **)=0;
    virtual HRESULT STDMETHODCALLTYPE get_SystemRelativeTime(INT64 *)=0;
    virtual HRESULT STDMETHODCALLTYPE get_ContentSize(Size *)=0;
};
struct Pool : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Recreate(IInspectable *,INT32,INT32,Size)=0;
    virtual HRESULT STDMETHODCALLTYPE TryGetNextFrame(Frame **)=0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameArrived(IUnknown *,INT64 *)=0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameArrived(INT64)=0;
    virtual HRESULT STDMETHODCALLTYPE CreateCaptureSession(Item *,Session **)=0;
};
struct PoolFactory : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateFreeThreaded(IInspectable *,INT32,INT32,Size,Pool **)=0;
};
struct InterfaceAccess : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID,void **)=0;
};
struct Closable : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Close()=0;
};
inline constexpr GUID item_id{0x79c3f95b,0x31f7,0x4ec2,{0xa4,0x64,0x63,0x2e,0xf5,0xd3,0x07,0x60}};
inline constexpr GUID item_factory_id{0x3628e81b,0x3cac,0x4c60,{0xb7,0xf4,0x23,0xce,0x0e,0x0c,0x33,0x56}};
inline constexpr GUID pool_factory_id{0x589b103f,0x6bbc,0x5df5,{0xa9,0x91,0x02,0xe2,0x8b,0x3b,0x66,0xd5}};
inline constexpr GUID session2_id{0x2c39ae40,0x7d2e,0x5044,{0x80,0x4e,0x8b,0x67,0x99,0xd4,0xcf,0x9e}};
inline constexpr GUID session3_id{0xf2cdd966,0x22ae,0x5ea1,{0x95,0x96,0x3a,0x28,0x93,0x44,0xc3,0xbe}};
inline constexpr GUID access_id{0xa9b3d012,0x3df2,0x4ee3,{0xb8,0xd1,0x86,0x95,0xf4,0x57,0xd3,0xc1}};
inline constexpr GUID closable_id{0x30d5a829,0x7fa4,0x4026,{0x83,0xbb,0xd7,0x5b,0xae,0x4e,0xa9,0x9e}};

template<typename T> HRESULT factory(const wchar_t *name,REFIID iid,ComPtr<T> &out) {
    HSTRING id{};
    HRESULT hr=WindowsCreateString(name,UINT32(wcslen(name)),&id);
    if(FAILED(hr)) return hr;
    hr=RoGetActivationFactory(id,iid,reinterpret_cast<void **>(out.ReleaseAndGetAddressOf()));
    WindowsDeleteString(id);
    return hr;
}
template<typename T> void close(ComPtr<T> &v) {
    if(v) {
        ComPtr<Closable> c;
        if(SUCCEEDED(v->QueryInterface(closable_id,reinterpret_cast<void **>(c.GetAddressOf()))))
            c->Close();
        v.Reset();
    }
}
struct WindowSession {
    ComPtr<Item> item;
    ComPtr<Pool> pool;
    ComPtr<Session> session;
    ComPtr<IInspectable> device;
    Size size{};
    void reset() {close(session); close(pool); item.Reset(); device.Reset();}
    ~WindowSession() {reset();}
    HRESULT start(HWND target, ID3D11Device *native,DXGI_FORMAT format) {
        reset();
        ComPtr<ItemFactory> item_factory;
        ComPtr<PoolFactory> pool_factory;
        ComPtr<IDXGIDevice> dxgi;
        HRESULT hr=factory(L"Windows.Graphics.Capture.GraphicsCaptureItem",item_factory_id,item_factory);
        if(FAILED(hr)) return hr;
        hr=item_factory->CreateForWindow(target,item_id,reinterpret_cast<void **>(item.GetAddressOf()));
        if(FAILED(hr)) return hr;
        hr=item->get_Size(&size);
        if(FAILED(hr) || size.width<=0 || size.height<=0) return FAILED(hr)?hr:E_FAIL;
        if(FAILED(hr=native->QueryInterface(IID_PPV_ARGS(&dxgi)))) return hr;
        if(FAILED(hr=CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(),&device))) return hr;
        hr=factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool",pool_factory_id,pool_factory);
        if(FAILED(hr)) return hr;
        if(FAILED(hr=pool_factory->CreateFreeThreaded(device.Get(),INT32(format),2,size,&pool))) return hr;
        if(FAILED(hr=pool->CreateCaptureSession(item.Get(),&session))) return hr;
        ComPtr<Session2> cursor;
        if(session->QueryInterface(session2_id,reinterpret_cast<void **>(cursor.GetAddressOf()))==S_OK && cursor)
            (void)cursor->put_IsCursorCaptureEnabled(0);
        // The OS enforces borderless capture authorization. Do not request
        // consent silently, change policy, or alter the indicator ourselves;
        // the recording border remains when the OS doesn't grant this setter.
        ComPtr<Session3> border;
        if(session->QueryInterface(session3_id,reinterpret_cast<void **>(border.GetAddressOf()))==S_OK && border)
            (void)border->put_IsBorderRequired(0);
        return session->StartCapture();
    }
    HRESULT newest(ComPtr<Frame> &result,ComPtr<ID3D11Texture2D> &texture) {
        for(int i=0;i<3;++i) {
            ComPtr<Frame> candidate;
            auto hr=pool->TryGetNextFrame(&candidate);
            if(FAILED(hr)) return hr;
            if(!candidate) break;
            close(result); result=std::move(candidate);
        }
        if(!result) return S_FALSE;
        Size actual{};
        HRESULT hr=result->get_ContentSize(&actual);
        if(FAILED(hr)) return hr;
        if(actual.width!=size.width || actual.height!=size.height) return DXGI_ERROR_ACCESS_LOST;
        ComPtr<IInspectable> surface;
        ComPtr<InterfaceAccess> access;
        if(FAILED(hr=result->get_Surface(&surface))) return hr;
        if(FAILED(hr=surface->QueryInterface(access_id,reinterpret_cast<void **>(access.GetAddressOf()))))
            return hr;
        return access->GetInterface(IID_PPV_ARGS(&texture));
    }
};
} // namespace tg::wgc
