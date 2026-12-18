#include "demo_win.hpp"
#include "overlay/theme.hpp"
#include <algorithm>
#include <stdexcept>

namespace tg {
namespace {
void fill(HDC dc,RECT r,COLORREF color) {
    auto b=CreateSolidBrush(color);FillRect(dc,&r,b);DeleteObject(b);
}
void text(HDC dc,int x,int y,int width,int px,COLORREF color,const std::wstring &value) {
    auto font=CreateFontW(-px,0,0,0,px>=24?FW_BOLD:FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_TT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
    auto old=SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,color);
    RECT r{x,y,x+width,y+px+12};
    DrawTextW(dc,value.c_str(),int(value.size()),&r,DT_LEFT|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
    SelectObject(dc,old);DeleteObject(font);
}
}
DemoWindow::~DemoWindow() {
    if(win_ && IsWindow(win_)) DestroyWindow(win_);
    for(auto image:images_) if(image) DeleteObject(image);
}
HWND DemoWindow::start(const std::filesystem::path &folder,const SeriesNavigation &s) {
    for(int i=0;i<2;++i) {
        auto path=folder/(i?L"world-1.bmp":L"world.bmp");
        if(!std::filesystem::is_regular_file(std::filesystem::symlink_status(path)) ||
           std::filesystem::file_size(path)>2*1024*1024) throw std::runtime_error("Missing demo BMP");
        images_[i]=static_cast<HBITMAP>(LoadImageW(nullptr,path.c_str(),IMAGE_BITMAP,0,0,LR_LOADFROMFILE|LR_CREATEDIBSECTION));
        BITMAP info{};
        if(!images_[i] || !GetObjectW(images_[i],sizeof(info),&info) ||
           info.bmWidth!=640 || info.bmHeight!=448 || info.bmBitsPixel!=24)
            throw std::runtime_error("Demo needs 640x448 24-bit atlas BMPs");
    }
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);wc.lpfnWndProc=dispatch;wc.lpszClassName=L"TeyvatGuide.Demo.R3";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if(!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("Cannot register demo window");
    RECT area{};SystemParametersInfoW(SPI_GETWORKAREA,0,&area,0);
    int w=std::clamp(int(area.right-area.left)-40,780,1360);
    int h=std::clamp(int(area.bottom-area.top)-40,580,820);
    win_=CreateWindowExW(0,wc.lpszClassName,L"TeyvatGuide · 离线练习场  /  SYNTHETIC DEMO",
        WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,area.left+(area.right-area.left-w)/2,
        area.top+(area.bottom-area.top-h)/2,w,h,nullptr,nullptr,wc.hInstance,this);
    if(!win_) throw std::runtime_error("Cannot create demo window");
    focus(s);
    ShowWindow(win_,SW_SHOW);UpdateWindow(win_);SetForegroundWindow(win_);return win_;
}
void DemoWindow::jump(int layer) {
    layer_=std::clamp(layer,0,1);
    cx_=std::clamp(int(starts_[layer_].x),120,520);
    cy_=std::clamp(int(starts_[layer_].y),120,328);
    if(win_) InvalidateRect(win_,nullptr,FALSE);
}
void DemoWindow::focus(const SeriesNavigation &s) {
    auto &nav=s.navigation();
    part_=s.part().number;index_=nav.index();pending_=nav.remaining();
    for(auto &p:s.route().points) if(p.layer>=0 && p.layer<=1)
        starts_[p.layer]={LONG(std::lround(p.x)),LONG(std::lround(p.y))};
    focus_=index_>=0?s.route().points[index_].layer:layer_;
    jump(focus_);
}
void DemoWindow::repaint(HDC dest) {
    RECT client{};GetClientRect(win_,&client);
    auto dc=CreateCompatibleDC(dest);
    auto surface=CreateCompatibleBitmap(dest,client.right,client.bottom);
    auto original=SelectObject(dc,surface);
    auto honey=RGB(255,209,102),ivory=RGB(249,244,235),muted=RGB(200,195,192);
    fill(dc,client,RGB(22,20,25));
    fill(dc,{0,0,client.right,6},RGB(232,69,60));
    fill(dc,{24,218,284,478},RGB(53,46,53));
    fill(dc,{30,224,278,472},honey);
    auto map=CreateCompatibleDC(dest);auto old=SelectObject(map,images_[layer_]);
    BitBlt(dc,region.x,region.y,240,240,map,cx_-120,cy_-120,SRCCOPY);
    SelectObject(map,old);DeleteDC(map);
    int m=client.right-330;
    text(dc,319,232,m,15,honey,L"TEYVAT GUIDE     /     练习场 · 合成数据");
    text(dc,318,266,m,28,ivory,part_label(part_)+L"    本集剩余 "+std::to_wstring(pending_)+L" 个");
    text(dc,319,313,m,17,muted,L"方向键移动   ·   Tab 换层   ·   Home 回到目标");
    text(dc,319,353,m,17,ivory,L"F7 下一集      F8 总览      F9 标记      F10 跳过");
    text(dc,319,389,m,17,ivory,L"Alt+Z 四秒内撤销      F11 隐藏 / 恢复");
    text(dc,319,434,m,15,honey,L"练习进度单独保存，关闭窗口即可退出。");
    text(dc,31,489,300,15,muted,L"地图层 "+std::to_wstring(layer_)+L"    X "+std::to_wstring(cx_)+
         L"    Y "+std::to_wstring(cy_));
    BitBlt(dest,0,0,client.right,client.bottom,dc,0,0,SRCCOPY);
    SelectObject(dc,original);DeleteObject(surface);DeleteDC(dc);
}
LRESULT CALLBACK DemoWindow::dispatch(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_NCCREATE) {
        auto c=reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(c->lpCreateParams));
    }
    auto self=reinterpret_cast<DemoWindow*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(self) switch(msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};auto dc=BeginPaint(w,&ps);
        if(self->win_) self->repaint(dc);
        EndPaint(w,&ps);return 0;
    }
    case WM_ERASEBKGND:return 1;
    case WM_CLOSE:PostQuitMessage(0);return 0;
    case WM_KEYDOWN:
        if(wp==VK_TAB) self->jump(1-self->layer_);
        else if(wp==VK_HOME) self->jump(self->focus_);
        else if(wp>=VK_LEFT && wp<=VK_DOWN) {
            self->cx_=std::clamp(self->cx_+5*((wp==VK_RIGHT)-(wp==VK_LEFT)),120,520);
            self->cy_=std::clamp(self->cy_+5*((wp==VK_DOWN)-(wp==VK_UP)),120,328);
            InvalidateRect(w,nullptr,FALSE);
        } else break;
        return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
} // namespace tg
