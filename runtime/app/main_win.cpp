#include "display_args.hpp"
#include "overlay/flagship_ux.hpp"
#include "pipeline.hpp"
#include "live_diag.hpp"
#include "gps_worker.hpp"
#include "nav_args.hpp"
#include "sound_win.hpp"
#include "demo_win.hpp"
#include "storage/config.hpp"
#include "storage/collectibles.hpp"
#include "overlay/overlay.hpp"
#include "overlay/capture_visibility.hpp"
#include "overlay/hud_model.hpp"
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <array>
#include <charconv>
#include <cwchar>
#include <cstring>
#include <filesystem>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace tg {
namespace {
constexpr UINT tray_message=WM_APP+11;
constexpr UINT_PTR timer_id=1;
constexpr int mark_id=101,undo_id=102,skip_id=103,visible_id=104,calibrate_id=105,
              quit_id=106,auto_id=107,theme_id=108,next_id=109,overview_id=110,
              prev_item_id=111,next_item_id=112,prev_page_id=113,next_page_id=114,detail_id=115,
              core_id=116,all_id=117,export_id=118,import_id=119,open_id=120,up_id=121,down_id=122,markers_id=123,official_id=124,hide_id=125,sound_id=126,nearest_id=127,nav_auto=128,nav_gps=129,nav_video=130,end_free=131,diag_id=132,near_mark_id=133,find_roi_id=134,reset_roi_id=135,opacity_id=136,scale85_id=137,scale100_id=138,scale115_id=139,autohide_id=140,capture_visibility_id=141;
constexpr int reopen_status=201;
namespace fs=std::filesystem;
constexpr int pick_begin=1000,done_begin=1400,reset_begin=1800,jump_begin=3000;
constexpr wchar_t title[]=L"TeyvatGuide";
constexpr wchar_t help[]=
    L"TeyvatGuide.exe [--route 路线.groute | --series series.json | --demo] [--part N] [--map 地图.gmap]\n"
    L"[--window 完整窗口标题] [--progress 进度.sqlite] [--diag-log 本地.log]\n"
    L"[--scale 0.125..4.63] [--rotation 0|auto] [--layer -1]\n"
    L"[--roi x,y,w,h] [--prompt x,y,w,h] [--loot x,y,w,h]\n"
    L"[--backend auto|wgc|dxgi|gdi] [--calibrate | --preview-roi] [--auto-mark-mode off|core|all]\n"
    L"[--nav-mode up_graph|video|terrain_guess] [--r12-save-navigation up_graph|video|terrain_guess]\n"
    L"[--config config.json] [--open] [--r4-status | --r4-list-part N | --r4-mark-part N]\n"
    L"[--r5-set-item N ORDINAL 0|1|2 | --r5-reset-part N] --expect-route SHA256\\n"
    L"[--r11-reset-official --series series.json] [--sound-cue on|off]\n"
    L"[--r15-save-display [--overlay-opacity 60..100] [--hud-scale 85..115] [--auto-hide-menus on|off] [--show-part-chain on|off] [--capture-visible on|off]]\n"
    L"[--export-progress 备份.json | --import-progress 备份.json]\n"
    L"[--allow-capture] 本次运行允许截图 / 录屏显示助手（仅实际 WGC 窗口采集时）。\n"
    L"[--theme itto|minimal] [--show-other-parts-markers on|off] [--detector detector.tgint8]\n\n"
    L"[--show-official-pins on|off] [--hide-completed on|off] [--r8-save-prefs --show-official-pins on|off]\n"
    L"Alt+E 标记附近同层点，Alt+N 最近导航，F7 切换分集，F8 总览，Alt+↑↓ 跳转，Alt+PgUp/PgDn 翻页。\n"
    L"F9 标记，Alt+Z 四秒内撤销，F10 跳过，F11 隐藏/恢复。\n"
    L"右键托盘图标可校准或退出。只在选定的前台窗口采集。\n"
    L"自动标记默认关闭；core 只含宝箱、神瞳、调查；all（旧 --auto-mark）含试验类型。";

std::wstring wide(const char *s) {
    int n=MultiByteToWideChar(CP_UTF8,0,s,-1,nullptr,0);
    if(n<=1) return L"未知错误";
    std::wstring out(n,0);
    MultiByteToWideChar(CP_UTF8,0,s,-1,out.data(),n);
    out.resize(n-1);
    return out;
}
// Read-only in-process viewer. No external program or file association runs,
 // and we never reopen a pathname after validating the bytes.
void show_diagnostics(HWND owner,const fs::path &path) {
    std::string content;
    if(!live_diag::read_log(path,content)) {
        MessageBoxW(owner,L"尚无可验证的诊断记录。",title,MB_OK|MB_ICONINFORMATION);return;
    }
    static const auto proc=+[](HWND h,UINT m,WPARAM w,LPARAM l)->LRESULT {
        if(m==WM_SIZE) {
            if(auto child=GetDlgItem(h,1)) MoveWindow(child,0,0,LOWORD(l),HIWORD(l),TRUE);
            return 0;
        }
        return DefWindowProcW(h,m,w,l);
    };
    WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=L"TeyvatGuide.ReadOnlyLog";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if(!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
    auto h=CreateWindowExW(WS_EX_TOOLWINDOW,wc.lpszClassName,L"TeyvatGuide · 本地诊断日志（只读）",
        WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,900,480,owner,nullptr,wc.hInstance,nullptr);
    if(!h) return;
    RECT r{};GetClientRect(h,&r);
    std::wstring lines;lines.reserve(content.size()*2);
    for(unsigned char c:content) {if(c=='\n') lines+=L'\r';lines+=wchar_t(c);}
    auto field=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",lines.c_str(),WS_VISIBLE|WS_CHILD|WS_VSCROLL|WS_HSCROLL|
        ES_READONLY|ES_MULTILINE|ES_AUTOVSCROLL|ES_AUTOHSCROLL,0,0,r.right,r.bottom,h,HMENU(1),wc.hInstance,nullptr);
    if(!field){DestroyWindow(h);return;}
    SendMessageW(field,EM_SETSEL,lines.size(),lines.size());SendMessageW(field,EM_SCROLLCARET,0,0);
    ShowWindow(h,SW_SHOW);
}
std::filesystem::path choose_route() {
    std::array<wchar_t,32768> path{};
    OPENFILENAMEW dialog{sizeof(OPENFILENAMEW)};
    dialog.lpstrFile=path.data();dialog.nMaxFile=DWORD(path.size());
    dialog.lpstrTitle=L"选择路线包或分集目录";
    dialog.lpstrFilter=L"TeyvatGuide 路线或分集\0*.groute;series.json\0分集目录\0*.json\0\0";
    dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetOpenFileNameW(&dialog)) {
        if(CommDlgExtendedError()) throw std::runtime_error("cannot open route picker");
        return {};
    }
    return path.data();
}
std::filesystem::path default_progress() {
    PWSTR root{};
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DEFAULT,nullptr,&root)))
        throw std::runtime_error("cannot locate LocalAppData; specify --progress");
    auto dir=std::filesystem::path(root)/L"TeyvatGuide";
    CoTaskMemFree(root);
    return dir/L"progress.sqlite";
}
fs::path exe_folder() {
    std::array<wchar_t,32768> buffer{};
    DWORD n=GetModuleFileNameW(nullptr,buffer.data(),DWORD(buffer.size()));
    if(!n || n>=buffer.size()) throw std::runtime_error("Cannot locate EXE");
    return fs::path(buffer.data()).parent_path();
}
fs::path default_config() {
    auto folder=exe_folder();
    auto probe=folder/(L".tg-write-"+std::to_wstring(GetCurrentProcessId())+L"-"+
                       std::to_wstring(GetTickCount64())+L".tmp");
    auto file=CreateFileW(probe.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                          FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    if(file!=INVALID_HANDLE_VALUE) {
        CloseHandle(file);
        auto cfg=folder/L"config.json";
        auto attr=GetFileAttributesW(cfg.c_str());
        if(attr==INVALID_FILE_ATTRIBUTES || !(attr&FILE_ATTRIBUTE_READONLY)) return cfg;
    }
    return default_progress().parent_path()/L"config.json";
}
enum class Dialog {save,restore};
fs::path choose(HWND owner,Dialog op) {
    std::array<wchar_t,32768> name{};
    OPENFILENAMEW d{sizeof(OPENFILENAMEW)};
    d.hwndOwner=owner;d.lpstrFile=name.data();d.nMaxFile=DWORD(name.size());
    d.lpstrTitle=op==Dialog::save?L"备份本系列进度":L"合并进度备份";
    d.lpstrFilter=L"进度备份\0*.json\0\0";
    d.lpstrDefExt=L"json";
    d.Flags=OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|(op==Dialog::save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if(op==Dialog::save?GetSaveFileNameW(&d):GetOpenFileNameW(&d)) return name.data();
    if(CommDlgExtendedError()) throw std::runtime_error("Cannot open file picker");
    return {};
}
void write_pipe(DWORD stream,const std::string &text) {
    auto handle=GetStdHandle(stream);DWORD n{};
    if(!handle || handle==INVALID_HANDLE_VALUE) return;
    for(std::size_t at=0;at<text.size();) {
        auto bytes=DWORD(std::min<std::size_t>(65536,text.size()-at));
        if(!WriteFile(handle,text.data()+at,bytes,&n,nullptr) || !n) return;
        at+=n;
    }
}
std::wstring report_text(const MigrationReport &r) {
    return L"已合并 "+std::to_wstring(r.applied())+L" 项（ID "+std::to_wstring(r.exact)+
        L"、确认编号 "+std::to_wstring(r.sequence)+L"、近邻 "+std::to_wstring(r.nearby)+L"、官方 "+std::to_wstring(r.official)+
        L"）。已有 "+std::to_wstring(r.existing)+L"，冲突保留原状 "+std::to_wstring(r.conflicts)+
        L"，未匹配 "+std::to_wstring(r.unmatched)+L"。";
}
double number(const std::wstring &s) {
    std::size_t n{};
    double a=std::stod(s,&n);
    if(n!=s.size() || !std::isfinite(a)) throw std::invalid_argument("invalid number");
    return a;
}
Rect rectangle(const std::wstring &s) {
    std::wistringstream stream(s);
    Rect r{};wchar_t a{},b{},c{};
    if(!(stream>>r.x>>a>>r.y>>b>>r.w>>c>>r.h) || a!=L',' || b!=L',' || c!=L',' ||
       stream.peek()!=std::char_traits<wchar_t>::eof() || r.x<0 || r.y<0 || r.w<4 || r.h<4)
        throw std::invalid_argument("ROI must be x,y,w,h in physical client pixels");
    return r;
}
MarkerFilter filter_arg(std::wstring_view value) {
    for(auto f:{MarkerFilter::all,MarkerFilter::current_part,MarkerFilter::chest,MarkerFilter::oculus,MarkerFilter::wingdrop,MarkerFilter::mora}) {
        const auto name=filter_name(f);
        if(value==std::wstring(name.begin(),name.end())) return f;
    }
    throw std::invalid_argument("unknown marker filter");
}
// Presentation-only options do not enter capture or tracking settings.
struct LiveSettings : Settings {CapturePreference capture_view;bool show_part_chain{true};};
std::optional<LiveSettings> parse(int argc,wchar_t **argv,bool batch) {
    LiveSettings s;
    bool explicit_config=false,mode_seen=false;
    // Load preferences before applying CLI overrides. Default config paths
    // must never pin an old package over the one shipped next to this EXE.
    for(int i=1;i<argc;++i) {
        std::wstring_view arg=argv[i];
        if(arg==L"--preview-roi") s.preview_only=true;
        if(arg==L"--config" && i+1<argc) {
            s.config=fs::absolute(argv[++i]);explicit_config=true;
        }
    }
    SavedConfig saved;
    if(!batch || explicit_config) {
        if(s.config.empty() && s.preview_only) {
            s.config=exe_folder()/L"config.json";
            if(!fs::exists(s.config)) s.config=default_progress().parent_path()/L"config.json";
        }
        if(s.config.empty()) s.config=default_config();
        if(_wcsicmp(s.config.extension().c_str(),L".json") ||
           !_wcsicmp(s.config.filename().c_str(),L"series.json"))
            throw std::invalid_argument("--config requires a separate .json file, not series.json");
        try {
            saved=load_config(s.config);
            s.boxes=saved.boxes;s.saved_mode=s.mode=saved.mode;s.config_scale=saved.default_scale;
            s.overlay_opacity=saved.overlay_opacity;s.hud_scale=saved.hud_scale;s.auto_hide_menus=saved.auto_hide_menus;
            s.capture_view.saved=saved.allow_capture;s.show_part_chain=saved.show_part_chain;
            s.theme=saved.minimal?Theme::minimal:Theme::itto;
            s.navigation_mode=saved.navigation_mode;
            s.show_other_parts_markers=saved.show_other_parts_markers;
            s.show_official_pins=saved.show_official_pins;s.marker_filter=saved.marker_filter;s.hide_completed=saved.hide_completed;s.sound_cue=saved.sound_cue;
        } catch(const std::exception &) {s.recover_config=true;}
    }
    for(int i=1;i<argc;++i) {
        std::wstring arg=argv[i];
        auto next=[&]()->std::wstring {
            if(++i>=argc || !*argv[i] || std::wstring_view(argv[i]).starts_with(L"--"))
                throw std::invalid_argument("missing argument; see --help");
            return argv[i];
        };
        if(arg==L"--help" || arg==L"-h") {
            if(batch) throw std::invalid_argument("do not combine a batch command with --help");
            MessageBoxW(nullptr,help,title,MB_OK);return {};
        }
        if(arg==L"--r4-r16-save-auto") {
            if(s.command()) throw std::invalid_argument("duplicate command");
            s.action=CatalogAction::status;s.save_auto_only=true;continue;
        }
        if(arg==L"--expect-auto-set") {
            auto val=next();
            if(!s.expected_auto_scope.empty() || val.size()!=64 ||
               !std::all_of(val.begin(),val.end(),[](auto ch){return (ch>=L'0'&&ch<=L'9')||(ch>=L'a'&&ch<=L'f');}))
                throw std::invalid_argument("invalid expected route-set digest");
            s.expected_auto_scope.assign(val.begin(),val.end());continue;
        }
        if(s.capture_view.consume(arg)) {
            if(batch || s.preview_only) throw std::invalid_argument("--allow-capture is a live HUD session option");
            continue;
        }
        if(s.consume(arg,next) || arg==L"--preview-roi") continue;
        if(arg==L"--open") s.force_open=true;
        else if(arg==L"--config") (void)next();
        else if(arg==L"--import-progress") s.import_file=next();
        else if(arg==L"--export-progress") s.export_file=next();
        else if(arg==L"--window") s.title=next();
        else if(arg==L"--scale") {
            if(s.cli_scale) throw std::invalid_argument("duplicate --scale");
            s.cli_scale=number(next());
            if(!desktop_scale(s.cli_scale)) throw std::invalid_argument("--scale range 0.125..4.63");
        } else if(arg==L"--stop-token") {
            auto token=next();
            if(!s.stop_token.empty() || !stop_token_valid(token))
                throw std::invalid_argument("invalid launcher signal");
            s.stop_token=token;
        }
        else if(arg==L"--rotation") {auto a=next();s.rotation=a==L"auto"?NAN:number(a);}
        else if(arg==L"--layer") {
            double n=number(next());
            if(n< -1 || n>63 || n!=std::trunc(n)) throw std::invalid_argument("invalid layer");
            s.layer=int(n);
        } else if(arg==L"--roi" || arg==L"--minimap") s.boxes.map=rectangle(next());
        else if(arg==L"--prompt") s.boxes.prompt=rectangle(next());
        else if(arg==L"--loot") s.boxes.loot=rectangle(next());
        else if(arg==L"--diag-log") {
            auto path=fs::absolute(next()).lexically_normal();
            if(_wcsicmp(path.extension().c_str(),L".log") || path.root_name().native().size()!=2 ||
               path.relative_path().native().find_first_of(L":*?")!=std::wstring::npos)
                throw std::invalid_argument("--diag-log requires a regular local .log path");
            s.diag_log=path;
        }
        else if(arg==L"--calibrate") s.calibrate=true;
        else if(arg==L"--auto-mark" || arg==L"--auto-mark-mode") {
            if(mode_seen) throw std::invalid_argument("duplicate auto-mark option");
            mode_seen=true;
            if(arg==L"--auto-mark") {
                s.mode=AutoMarkMode::all; // legacy shorthand; not a V3 mode choice
                continue;
            }
            s.explicit_mode=true;
            auto v=next();
            if(v==L"off") s.mode=AutoMarkMode::off;
            else if(v==L"core") s.mode=AutoMarkMode::core;
            else if(v==L"all") s.mode=AutoMarkMode::all;
            else throw std::invalid_argument("--auto-mark-mode must be off, core or all");
        }
        else if(arg==L"--detector") s.detector=Model::read(next());
        else if(arg==L"--nav-mode" || arg==L"--navigation-mode") s.navigation_mode=nav_arg(next());
        else if(arg==L"--sound-cue") s.sound_cue=marker_choice(next());
        else if(arg==L"--hide-completed") s.hide_completed=marker_choice(next());
        else if(arg==L"--marker-filter") s.marker_filter=filter_arg(next());
        else if(arg==L"--show-official-pins") s.show_official_pins=marker_choice(next());
        else if(arg==L"--show-other-parts-markers") s.show_other_parts_markers=marker_choice(next());
        else if(arg==L"--theme") {
            auto v=next();
            if(v==L"itto") s.theme=Theme::itto;
            else if(v==L"minimal") s.theme=Theme::minimal;
            else throw std::invalid_argument("--theme expects itto or minimal");
        }
        else if(arg==L"--backend") {
            auto name=next();
            if(name==L"auto") s.backend=Backend::automatic;
            else if(name==L"wgc") s.backend=Backend::wgc;
            else if(name==L"dxgi") s.backend=Backend::dxgi;
            else if(name==L"gdi") s.backend=Backend::gdi;
            else throw std::invalid_argument("unknown backend");
        } else if(!arg.empty() && arg.front()!=L'-' && s.route.empty()) s.route=arg;
        else throw std::invalid_argument("unknown argument; use --help");
    }
    if(s.save_auto_only && (!s.explicit_mode || s.route.empty() || s.expected_auto_scope.empty() || s.demo ||
           explicit_config || s.force_open || !s.progress.empty() || s.preview_only))
            throw std::invalid_argument("choose a verified real series, set and mode");
    if(!s.stop_token.empty() && (s.preview_only || batch || s.force_open))
        throw std::invalid_argument("launcher signal is for live/demo HUD only");
    if(int(!s.import_file.empty())+int(!s.export_file.empty())+int(s.command())>1)
        throw std::invalid_argument("Choose only one progress operation");
    if(s.preview_only) {
        if(batch || s.demo || s.force_open || s.calibrate || s.part || !s.expected_route.empty() || !s.route.empty() ||
           !s.map.empty() || !s.progress.empty())
            throw std::invalid_argument("--preview-roi only accepts window, theme and sampling box settings");
        s.mode=AutoMarkMode::off;
        return s;
    }
    if(s.mutates() && s.route.empty() && !s.demo)
        throw std::invalid_argument("修改手账必须指定 --series 或 --demo。");
    if(s.force_open) {
        if(batch || s.demo || !s.route.empty())
            throw std::invalid_argument("--open is interactive only; do not combine with package paths or --demo");
        s.route=choose_route();
        if(s.route.empty()) return {};
    } else if(explicit_config && !s.demo && s.route.empty() && !saved.route.empty()) {
        s.route=saved.route;
        if(s.map.empty()) s.map=saved.map;
    }
    auto local=default_progress().parent_path();
    resolve_package(s,exe_folder(),local,s.import_file.empty() && s.export_file.empty());
    if(s.demo) {
        if(!s.import_file.empty() || !s.export_file.empty())
            throw std::invalid_argument("Demo progress is isolated; no import/export in demo mode");
        s.mode=AutoMarkMode::off;s.boxes={DemoWindow::region,{},{}};
        s.scale=1;s.rotation=0;s.layer=-1;s.title.clear();
    }
    return s;
}
HWND foreground(const Settings &s) {
    HWND w=GetForegroundWindow();
    if(!w || !IsWindowVisible(w) || IsIconic(w)) return nullptr;
    if(s.demo) return w==s.demo_hwnd?w:nullptr;
    wchar_t text[512]{};
    GetWindowTextW(w,text,512);
    if(!s.title.empty()) return text==s.title?w:nullptr;
    if(!wcscmp(text,L"原神") || !wcscmp(text,L"Genshin Impact") || !wcscmp(text,L"云·原神") || !wcscmp(text,L"云原神") ||
       !wcscmp(text,L"Genshin Impact Cloud") || !wcscmp(text,L"Genshin Impact · Cloud")) return w;
    wchar_t cls[64]{};if(!GetClassNameW(w,cls,64) || wcscmp(cls,L"UnityWndClass")) return nullptr;
    DWORD pid{};GetWindowThreadProcessId(w,&pid);
    HANDLE proc=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!proc) return nullptr;
    wchar_t path[32768];DWORD size=DWORD(std::size(path));
    BOOL ok=QueryFullProcessImageNameW(proc,0,path,&size);CloseHandle(proc);
    if(!ok || GetForegroundWindow()!=w) return nullptr;
    const wchar_t *base=wcsrchr(path,L'\\');base=base?base+1:path;
    return !_wcsicmp(base,L"GenshinImpact.exe") || !_wcsicmp(base,L"YuanShen.exe")?w:nullptr;
}
HICON make_tray_icon(Theme theme) {
    BITMAPINFO info{};
    auto &header=info.bmiHeader;
    header.biSize=sizeof(header);header.biWidth=32;header.biHeight=-32;
    header.biPlanes=1;header.biBitCount=32;header.biCompression=BI_RGB;
    void *bits{};
    auto color=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    std::array<Byte,128> zeros{};
    auto mask=CreateBitmap(32,32,1,1,zeros.data());
    HICON handle{};
    if(color && mask && bits) {
        auto pixels=tray_pixels(theme);
        std::memcpy(bits,pixels.data(),sizeof(pixels));
        ICONINFO icon{TRUE,0,0,mask,color};
        handle=CreateIconIndirect(&icon);
    }
    if(color) DeleteObject(color);
    if(mask) DeleteObject(mask);
    if(!handle) throw std::runtime_error("cannot create tray icon");
    return handle;
}
struct App {
    LiveSettings options;
    Series catalog;
    gt_map_info info{};
    std::unique_ptr<SeriesNavigation> session;
    std::unique_ptr<MarkerGrid> markers;
    ActiveLeg leg;
    const Point *custom{},*gps_goal{};
    const Teleport *gps_anchor{};
    std::unique_ptr<UpTrailGraph> graph;
    std::unique_ptr<GpsWorker> gps_worker;
    std::optional<NavXY> gps_from;
    double gps_requested{-1};
    bool closest_route{},custom_done{};int custom_part{-1},custom_index{-1};
    int custom_state()const {return !custom?0:custom_part<0?session->official_state(custom->id):session->at(custom_part)->state(custom_index);}
    NavigationMode requested_mode{NavigationMode::up_graph};
    std::shared_ptr<const NavPlan> metrics_plan;
    NavXY metrics_origin{},metrics_aim{};
    NavCue metrics_turn{};
    size_t metrics_first{1};NavXY metrics_point{};
    double metrics_remaining{};

    void clear_free() {custom=nullptr;custom_part=custom_index=-1;custom_done=false;closest_route=false;gps_goal=nullptr;}

    TeleportStage teleport;
    std::unique_ptr<Overlay> overlay;
    std::unique_ptr<RoiPreview> preview;
    PreviewTime preview_clock;
    DemoWindow demo;
    fs::path reopen;
    std::unique_ptr<Pipeline> pipeline;
    HWND owner{},target{};
    std::unique_ptr<void,decltype(&CloseHandle)> stop_event{nullptr,CloseHandle};
    HMONITOR monitor{};
    UINT dpi{};
    int client_w{},client_h{};
    NOTIFYICONDATAW tray{};
    bool visible{true},registered{},warned_keys{},bad_layout{},pending_calibration{};
    bool overview{},menu_open{},cursor_warning{},arrow_keys{},official_invalid{};
    EditLatch edit;bool pin_pass{},locate_pending{};double lost_since{-1.};
    ElevationPair levels;
    live_diag::Logger logger;
    bool logged{};
    CaptureHealth last_capture_health{CaptureHealth::ok};
    int last_tray{-1},official_total{};
    double calibrate_until{},next_render{},cue_until{};
    double proposal_time{-1};
    std::uint64_t proposal_revision{};
    int proposal{-1},part_page{-1},item_page{-1};
    bool permitted_auto_cycle{};
    PassBy pass_by;
    Cue cue{};
    SoundPlayer sounds;
    int cue_ordinal{},cue_part{},cue_remaining{};
    UINT tick_ms{};
    explicit App(LiveSettings s):options(std::move(s)) {
        if(!options.stop_token.empty()) {
            // Only a launcher-created, unpredictable, per-launch named event.
            // Never enumerate windows or processes; the child can wait, not signal.
            auto name=L"Local\\TeyvatGuideStop_"+options.stop_token;
            stop_event.reset(OpenEventW(SYNCHRONIZE,FALSE,name.c_str()));
            if(!stop_event) throw std::runtime_error("无法连接本次引导，请从启动页重新开始。");
        }
        if(options.preview_only) {preview=std::make_unique<RoiPreview>();return;}
        catalog=open_catalog(options,info,options.scale,options.rotation,options.layer);
        options.scale=options.demo?1.:preferred_scale(options.cli_scale,options.config_scale,catalog.default_scale);
        permitted_auto_cycle=!options.demo && catalog.auto_mark_allowed && !catalog.auto_scope.empty();
        if(!options.expected_auto_scope.empty() &&
           (!permitted_auto_cycle || options.expected_auto_scope!=catalog.auto_scope))
            throw std::runtime_error("路线集合已变化，请刷新后重新选择自动标记档位。");
        if(!permitted_auto_cycle) options.mode=AutoMarkMode::off;
        else {
            auto file=options.config.empty()?default_config():options.config;
            AutoMarkMode saved=AutoMarkMode::off;
            try {saved=read_auto_choice(file,catalog.auto_scope);} catch(const std::exception &) {}
            options.saved_auto_for_status=mode_name(saved);
            if(!options.explicit_mode) options.mode=saved;
        }
        if(options.command()) return;
        session=std::make_unique<SeriesNavigation>(catalog,options.progress,true,!options.batch());
        std::vector<Point> official;
        if(!options.demo) {
            try {official=load_official_collectibles(catalog,info);}
            catch(const std::exception &) {official_invalid=true;}
        }
        session->bind_official(official);official_total=int(official.size());
        if(!options.demo && !options.import_file.empty()) session->enable_automatic_backups(true);
        if(options.batch()) return;
        if(!options.demo) {
            session->enable_automatic_backups();
            if(options.diag_log.empty()) {
                options.diag_log=default_progress().parent_path()/L"live_diag.log";
                std::error_code error;fs::create_directory(options.diag_log.parent_path(),error);
            }
            logger.set_path(options.diag_log);
        }
        sounds.start();
        if(!options.demo) {
            graph=std::make_unique<UpTrailGraph>(catalog,info.pixels_per_meter);
            gps_worker=std::make_unique<GpsWorker>(catalog.folder,catalog.verified_map_sha256,graph.get());
        }
        markers=std::make_unique<MarkerGrid>(catalog,std::move(official));
        overlay=std::make_unique<Overlay>(session->route());
        pending_calibration=options.calibrate;
    }
    ~App() {
        pipeline.reset();
        hotkeys(false);
        if(overlay) overlay->release();
        if(tray.hWnd) Shell_NotifyIconW(NIM_DELETE,&tray);
        if(tray.hIcon) DestroyIcon(tray.hIcon);
        if(owner && IsWindow(owner)) DestroyWindow(owner);
    }
    void chime(sound::Cue c) noexcept {sounds.play(options.sound_cue,c);}
    void notice(const wchar_t *body,bool warning=false) {
        tray.uFlags=NIF_INFO;
        tray.dwInfoFlags=warning?NIIF_WARNING:NIIF_INFO;
        std::swprintf(tray.szInfoTitle,std::size(tray.szInfoTitle),L"%ls",title);
        std::swprintf(tray.szInfo,std::size(tray.szInfo),L"%.250ls",body);
        Shell_NotifyIconW(NIM_MODIFY,&tray);
    }
    void store() {
        if(options.demo || options.batch()) return;
        try {
            for(auto &protected_file:{options.route,options.map,options.progress,catalog.folder/L"series.json",catalog.folder/L"official_collectibles.json",catalog.folder/L"official_teleports.json"}) {
                std::error_code ec;
                if(fs::equivalent(protected_file,options.config,ec) && !ec)
                    throw std::runtime_error("config path aliases route data");
            }
            if(options.recover_config && fs::exists(options.config)) {
                auto old=options.config;
                old+=L".invalid-"+std::to_wstring(GetTickCount64());
                fs::rename(options.config,old);
                options.recover_config=false;
                notice(L"旧设置损坏，已保留 .invalid 副本并使用新设置。",true);
            }
            save_config(options.config,{options.route,options.map,options.boxes,
                        options.theme==Theme::minimal,
                        catalog.auto_mark_allowed && !catalog.auto_mark_requires_opt_in?
                            options.mode:options.saved_mode,
                        options.config_scale,options.show_other_parts_markers,options.show_official_pins,options.marker_filter,options.hide_completed,options.sound_cue,options.navigation_mode,options.overlay_opacity,options.hud_scale,options.auto_hide_menus,options.capture_view.saved,options.show_part_chain});
            if(permitted_auto_cycle && options.explicit_mode) save_auto_choice(options.config,catalog.auto_scope,options.mode);
        } catch(const std::exception &) {notice(L"配置保存失败。当前会话仍有效；进度单独保存。",true);}
    }
    int backup(const fs::path &file) {
        auto path=fs::absolute(file).lexically_normal();
        if(_wcsicmp(path.extension().c_str(),L".json"))
            throw std::runtime_error("备份文件必须为 .json。");
        auto aliases=[&](const fs::path &a) {
            std::error_code ec;
            return !a.empty() && (!_wcsicmp(path.c_str(),fs::absolute(a).lexically_normal().c_str()) ||
                                  (fs::equivalent(path,a,ec) && !ec));
        };
        if(aliases(options.config) || aliases(options.route) || aliases(options.progress) ||
           aliases(options.map) || aliases(catalog.folder/L"series.json") ||
           aliases(catalog.folder/L"official_collectibles.json") || aliases(catalog.folder/L"official_teleports.json") ||
           !_wcsicmp(path.filename().c_str(),L"official_teleports.json") ||
           !_wcsicmp(path.filename().c_str(),L"official_collectibles.json") ||
           !_wcsicmp(path.filename().c_str(),L"series.json"))
            throw std::runtime_error("备份不能覆盖路线、地图、配置或进度数据库。");
        return session->backup(path);
    }
    int batch_run() {
        std::string line;
        if(options.save_auto_only) {
            if(!permitted_auto_cycle || options.expected_auto_scope!=catalog.auto_scope)
                throw std::runtime_error("路线未验证，未保存。");
            line=save_catalog_auto(default_config(),catalog,options.expected_auto_scope,options.mode);
        } else if(options.command()) line=catalog_command(options,catalog);
        else if(!options.import_file.empty()) line=session->restore(options.import_file).json();
        else line="{\"exported_parts\":"+std::to_string(backup(options.export_file))+"}";
        write_pipe(STD_OUTPUT_HANDLE,line+"\n");return 0;
    }
    void overview_keys(bool on) {
        if(on==arrow_keys) return;
        arrow_keys=on;
        if(!on) {
            UnregisterHotKey(owner,up_id);UnregisterHotKey(owner,down_id);
        } else {
            bool up=RegisterHotKey(owner,up_id,MOD_NOREPEAT,VK_UP);
            bool down=RegisterHotKey(owner,down_id,MOD_NOREPEAT,VK_DOWN);
            if((!up || !down) && !warned_keys) {
                warned_keys=true;notice(L"方向键已被占用。请用 Alt+↑↓ 选择待收集点。",true);
            }
        }
    }
    void hotkeys(bool active) {
        if(!active) overview_keys(false);
        if(active==registered) return;
        registered=active;
        if(!active) {
            for(int id:{mark_id,undo_id,skip_id,visible_id,next_id,overview_id,prev_item_id,next_item_id,prev_page_id,next_page_id,nearest_id,near_mark_id}) UnregisterHotKey(owner,id);
            return;
        }
        bool ok=options.demo || RegisterHotKey(owner,nearest_id,MOD_NOREPEAT|MOD_ALT,'N');
        if(!options.demo) ok=RegisterHotKey(owner,near_mark_id,MOD_NOREPEAT|MOD_ALT,'E') && ok;
        ok=RegisterHotKey(owner,mark_id,MOD_NOREPEAT,VK_F9) && ok;
        ok=RegisterHotKey(owner,undo_id,MOD_NOREPEAT|MOD_ALT,'Z') && ok;
        ok=RegisterHotKey(owner,skip_id,MOD_NOREPEAT,VK_F10) && ok;
        ok=RegisterHotKey(owner,visible_id,MOD_NOREPEAT,VK_F11) && ok;
        ok=RegisterHotKey(owner,next_id,MOD_NOREPEAT,VK_F7) && ok;
        ok=RegisterHotKey(owner,overview_id,MOD_NOREPEAT,VK_F8) && ok;
        ok=RegisterHotKey(owner,prev_item_id,MOD_NOREPEAT|MOD_ALT,VK_UP) && ok;
        ok=RegisterHotKey(owner,next_item_id,MOD_NOREPEAT|MOD_ALT,VK_DOWN) && ok;
        ok=RegisterHotKey(owner,prev_page_id,MOD_NOREPEAT|MOD_ALT,VK_PRIOR) && ok;
        ok=RegisterHotKey(owner,next_page_id,MOD_NOREPEAT|MOD_ALT,VK_NEXT) && ok;
        if(!ok && !warned_keys) {
            warned_keys=true;
            notice(L"部分快捷键已被占用，请使用托盘菜单。",true);
        }
    }
    static std::wstring menu_label(std::wstring text) {
        std::wstring escaped;
        for(auto c:text) {escaped+=c;if(c==L'&') escaped+=c;}
        return escaped;
    }
    void menu() {
        HMENU m=CreatePopupMenu();
        if(!m) return;
        if(preview) {
            AppendMenuW(m,MF_STRING,quit_id,L"退出采集框预览");
            POINT cursor{};GetCursorPos(&cursor);SetForegroundWindow(owner);
            int id=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,cursor.x,cursor.y,0,owner,nullptr);
            DestroyMenu(m);PostMessageW(owner,WM_NULL,0,0);
            if(id==quit_id) PostQuitMessage(0);
            return;
        }
        auto &s=*session;
        auto &nav=s.navigation();
        auto insert=[](HMENU parent,int id,const std::wstring &name,bool enabled=true,bool checked=false) {
            AppendMenuW(parent,MF_STRING|(enabled?0:MF_GRAYED)|(checked?MF_CHECKED:0),UINT_PTR(id),name.c_str());
        };
        auto add=[&](int id,const wchar_t *name,bool enabled=true,bool checked=false) {
            insert(m,id,name,enabled,checked);
        };
        auto sub=[](HMENU parent,const std::wstring &name) {
            auto child=CreatePopupMenu();
            if(child && !AppendMenuW(parent,MF_POPUP,reinterpret_cast<UINT_PTR>(child),name.c_str())) {
                DestroyMenu(child);return HMENU{};
            }
            return child;
        };
        add(mark_id,custom?L"标记自由导航点\tF9":L"标记当前点\tF9",custom || nav.index()>=0);
        if(!options.demo) add(near_mark_id,L"标记身边点位\tAlt+E");
        add(skip_id,L"跳过当前点\tF10",nav.index()>=0);
        add(undo_id,L"撤销上次标记或跳过\tAlt+Z",s.can_undo(seconds()));
        add(detail_id,L"当前点完整提示",nav.index()>=0);
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        add(overview_id,L"分集与待收集总览\tF8",true,overview);
        add(next_id,L"切换至下一未清分集\tF7",s.next_unfinished()>=0);
        if(auto group=sub(m,L"分集进度与管理")) {
            for(int i=0;i<int(catalog.parts.size());++i) {
                auto &p=catalog.parts[i];auto n=s.at(i);
                auto label=part_label(p.number)+L"  "+menu_label(compact(wide(p.title.c_str()),18))+
                           L"  "+part_status(n,p.metadata_only());
                if(i==s.current()) label=L"● "+label;
                if(!n) {insert(group,0,label,false);continue;}
                if(auto actions=sub(group,label)) {
                    insert(actions,pick_begin+i,L"切换至此分集",true,i==s.current());
                    insert(actions,done_begin+i,L"整集标为已清…",n->remaining()>0);
                    insert(actions,reset_begin+i,L"重置此分集…",n->completed() || n->skipped());
                }
            }
        }
        add(prev_item_id,L"上一个待收集点\tAlt+↑",nav.remaining()>0);
        add(next_item_id,L"下一个待收集点\tAlt+↓",nav.remaining()>0);
        if(nav.remaining()) if(auto list=sub(m,L"跳转到待收集 / 跳过点")) {
            HMENU group=list;
            int slot=0;
            for(int i:nav.pending()) {
                if(nav.remaining()>28 && slot%28==0) {
                    group=sub(list,std::to_wstring(slot+1)+L"–"+std::to_wstring(std::min(slot+28,nav.remaining())));
                }
                auto &point=s.route().points[i];
                auto label=L"#"+std::to_wstring(i+1)+L"  "+std::wstring(kind_title(kind_of(point.kind)))+
                           (nav.state(i)==2?L"  [跳过]  ":L"  ")+
                           menu_label(compact(wide((point.hint.empty()?point.id:point.hint).c_str()),24));
                if(group) insert(group,jump_begin+i,label,true,i==nav.index());
                ++slot;
            }
        }
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        add(visible_id,L"显示并运行\tF11",true,visible);
        add(theme_id,L"极简模式",true,options.theme==Theme::minimal);
        add(markers_id,L"地图显示其他分 P 的点位",true,options.show_other_parts_markers);
        add(official_id,L"显示官方点位",true,options.show_official_pins);
        add(sound_id,L"标记提示音",true,options.sound_cue);
        add(hide_id,L"隐藏已收集点位",true,options.hide_completed);
        if(!options.demo) {
            if(auto group=sub(m,L"导航模式")) {
                insert(group,nav_auto,L"攻略主实录寻路（默认 · 仅走攻略主实录路）",true,options.navigation_mode==NavigationMode::up_graph);
                insert(group,nav_gps,L"地形估算寻路（试验 · 可能遇崖）",true,options.navigation_mode==NavigationMode::terrain_guess);
                insert(group,nav_video,L"仅当前分 P 原轨迹",true,options.navigation_mode==NavigationMode::video);
                if(custom) insert(group,end_free,L"结束自由导航");
            }
        }
        if(!options.demo) {
            if(!catalog.auto_mark_allowed) add(auto_id,L"路线待核对 · 仅 F9 手动标记",false);
            else if(auto group=sub(m,L"自动标记模式")) {
                if(catalog.auto_mark_requires_opt_in)
                    insert(group,0,L"默认关闭 · 仅对当前已验证路线集保存选择",false,false);
                insert(group,auto_id,L"关闭 · 仅 F9 手动",true,options.mode==AutoMarkMode::off);
                insert(group,core_id,L"核心自动识别（宝箱 / 冰神瞳 / 调查）",true,options.mode==AutoMarkMode::core);
                insert(group,all_id,L"全部自动识别（试验）",true,options.mode==AutoMarkMode::all);
            }
            add(export_id,L"导出本系列进度…");
            add(import_id,L"导入并合并进度…");
            add(open_id,L"打开其他路线或分集…");
        }
        add(calibrate_id,L"显示 5 秒采集框");
        if(!options.demo) {
            add(find_roi_id,L"自动查找小地图位置");
            add(reset_roi_id,L"恢复默认小地图框");
            if(auto g=sub(m,L"引导显示")) {
                insert(g,opacity_id,L"切换透明度 · 当前 "+std::to_wstring(options.overlay_opacity)+L"%");
                insert(g,scale85_id,L"HUD 缩放 85%",true,options.hud_scale==85);
                insert(g,scale100_id,L"HUD 缩放 100%",true,options.hud_scale==100);
                insert(g,scale115_id,L"HUD 缩放 115%",true,options.hud_scale==115);
                insert(g,capture_visibility_id,L"允许截图 / 录屏可见（WGC）",true,options.capture_view.enabled());
                insert(g,autohide_id,L"菜单/过场自动收起",true,options.auto_hide_menus);
            }
        }
        if(!options.demo) add(diag_id,L"打开实时诊断日志",logged);
        add(quit_id,L"退出");
        overview_keys(false);edit.cancel((GetAsyncKeyState(VK_MENU)&0x8000)!=0);menu_open=true;
        pipeline->activate(nullptr,{});overlay->hide();
        POINT cursor{};GetCursorPos(&cursor);SetForegroundWindow(owner);
        int id=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,cursor.x,cursor.y,0,owner,nullptr);
        DestroyMenu(m);PostMessageW(owner,WM_NULL,0,0);menu_open=false;
        if(id) command(id);
    }
    void save_cursor() {
        try {session->remember();}
        catch(const std::exception &) {
            if(!cursor_warning) notice(L"当前分集位置保存失败。已写入的收集状态不受影响。",true);
            cursor_warning=true;
        }
    }
    int suggest(double now) const {
        return session->suggest(pipeline->snapshot(),now,info.pixels_per_meter);
    }
    void hud_command(const HudClick &c,const View &v) {
        auto &s=*session;
        const auto now=seconds();const auto a=c.action;
        // Validate again at the write boundary: neither a previous hit grid nor a
        // free-form window message is an authority to edit point IDs.
        if(!visible || !pipeline || menu_open || pending_calibration || now<calibrate_until ||
           !v.game || foreground(options)!=v.game || !IsWindowVisible(v.game) || IsIconic(v.game) ||
           v.overview!=overview || (!overview && ((!v.edit_mode && !v.world.valid()) || (GetAsyncKeyState(VK_ESCAPE)&0x8000))) ||
           c.revision!=s.revision() || !s.at(c.part)) return;
        // Toolbar actions need no tracking pose. Pins require the original
        // bound identity, a fresh proof on the same layer and <=6px motion.
        if(!overview && v.world.valid()) {
            auto fresh=pipeline->snapshot();
            if(!fresh.world.valid() || fresh.world_held || !fresh.world_fresh(now) || fresh.world.layer!=v.world.layer ||
               fresh.epoch!=v.measured_world.epoch || fresh.world.width!=v.world.width || fresh.world.height!=v.world.height) return;
        }
        if(c.projected) {
            const auto fix=pipeline->snapshot();const auto &w=fix.world;
            if(pin_pass || overview || !pin_action(a.kind) || !v.world.valid() || !w.valid() ||
               fix.world_held || !fix.world_fresh(now) || fix.epoch!=c.world_epoch || c.world_epoch!=v.measured_world.epoch || w.layer!=v.world.layer || w.width!=v.world.width || w.height!=v.world.height)
                return;
            const Point *point=nullptr;
            if(!c.official_pin.empty()) point=markers->official(c.official_pin);
            else if(auto *route=catalog.parts[c.part].route.get();route && c.index>=0 && c.index<int(route->points.size()))
                point=&route->points[c.index];
            if(!point || point->layer!=w.layer || !w.contains(w.sx(point->x),w.sy(point->y)) ||
               !pin_drift_ok(c.pin_x,c.pin_y,w.sx(point->x),w.sy(point->y))) return;
        } else if(!overview && pin_action(a.kind)) return;
        const auto &p=catalog.parts[c.part];
        if(c.route_key.empty() || p.progress_key!=c.route_key || !p.route || c.index < -1 ||
           c.index>=int(p.route->points.size()) || (c.index>=0 && s.at(c.part)->state(c.index)!=c.old_state)) return;
        using A=HudActionKind;
        bool addressed=(a.kind==A::inspect_pin && a.official_id.empty()) || a.kind==A::open_video_timestamp || a.kind==A::jump_item || a.kind==A::toggle_item_done || a.kind==A::select_part;
        if(addressed) {
            if(a.part!=c.part || a.index!=c.index) return;
            if(a.kind!=A::select_part && c.index<0) return;
        } else if(c.part!=s.current() || c.index!=s.navigation().index()) return;
        if(((a.kind==A::mark && !custom) || a.kind==A::skip || a.kind==A::toggle_item_done) &&
           (c.index<0 || (catalog.map_sha256.empty() && p.route->map_sha256.empty()))) return;
        switch(a.kind) {
        case A::toggle_part_chain:if(v.world.valid()){options.show_part_chain=!options.show_part_chain;store();tick();}return;
        case A::toggle_allow_capture:if(v.world.valid() && !options.demo && (options.backend==Backend::wgc || options.backend==Backend::automatic))command(capture_visibility_id,&c);return;
        case A::open_video_timestamp: {
            if(!c.projected || overview || options.demo || !c.official_pin.empty() || !a.official_id.empty() ||
               !p.available() || p.route->bvid!=catalog.bvid || p.route->part!=p.number) return;
            const auto t=p.route->points.at(c.index).t;
            const auto url=hud::bilibili_timestamp_url(catalog.bvid,p.number,t);
            if(!(t>0) || !url.starts_with(hud::bilibili_prefix))return;
            const std::wstring address(url.begin(),url.end());
            if(reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",address.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
                notice(L"未能打开攻略，请检查默认浏览器。",true);
            return;
        }
        case A::inspect_pin:
            if(!c.projected || !v.world.valid())return;
            if(!a.official_id.empty() && (options.demo || !options.show_official_pins || c.official_map.empty() ||
               c.official_map!=catalog.verified_map_sha256 || c.official_pin!=a.official_id ||
               s.official_state(c.official_pin)!=c.official_old))return;
            overlay->inspect(c,v.world.layer);tick();return;
        case A::drawer_toggle:if(v.world.valid()){overlay->toggle_drawer();tick();}return;
        case A::card_close:overlay->dismiss_spot();tick();return;
        case A::pin_controls:edit.toggle((GetAsyncKeyState(VK_MENU)&0x8000)!=0);tick();return;
        case A::pin_passthrough:if(v.world.valid()){pin_pass=!pin_pass;tick();}return;
        case A::calibrate_roi:command(options.demo?calibrate_id:find_roi_id,&c);return;
        case A::nearest:command(nearest_id,&c);return;
        case A::end_free:command(end_free,&c);return;
        case A::cycle_nav:command(options.navigation_mode==NavigationMode::up_graph?nav_video:options.navigation_mode==NavigationMode::video?nav_gps:nav_auto,&c);return;
        case A::nav_official: {
            if(overview || options.demo || !v.world.valid() || !options.show_official_pins ||
               c.official_map.empty() || c.official_map!=catalog.verified_map_sha256 ||
               c.official_pin!=a.official_id || s.official_state(c.official_pin)!=c.official_old) return;
            auto *pin=markers->official(c.official_pin);
            if(!pin || pin->layer!=v.world.layer) return;
            choose_free(pin);tick();return;
        }
        case A::toggle_official_pin_done:
            if(overview || options.demo || !v.world.valid() || !options.show_official_pins ||
               c.official_map!=catalog.verified_map_sha256 || c.official_pin.empty() || c.official_pin!=a.official_id ||
               !visible_completion(options.hide_completed,c.official_old,false) ||
               !s.toggle_official(c.official_map,c.official_pin,c.official_old,c.revision,now)) return;
            // This operation does not write a route cursor or update the pipeline target.
            if(custom && custom_part<0 && custom->id==c.official_pin) {
                if(!c.official_old) {clear_free();pipeline->target(s.route(),s.navigation().index(),options.mode);}
                else custom_done=false;
            }
            chime(c.official_old?sound::Cue::undo:sound::Cue::mark);
            cue=c.official_old?Cue::official_restored:Cue::official_marked;cue_until=now+4.;tick();return;
        case A::accept_proposal:case A::accept_next_part:
            if(overview || v.world.valid() || a!=proposal_action(s.navigation().cleared(),
                v.proposal,s.next_unfinished()) || a!=proposal_action(s.navigation().cleared(),
                suggest(now),s.next_unfinished()) || a.part==s.current() || !s.at(a.part) || !s.at(a.part)->remaining()) return;
            command(pick_begin+a.part,&c);return;
        case A::toggle_sound_cue:command(sound_id,&c);return;
        case A::toggle_hide_completed:command(hide_id,&c);return;
        case A::select_part: if(overview) command(pick_begin+a.part,&c);return;
        case A::jump_item: case A::toggle_item_done:
            if(overview || v.world.valid()) command(0,&c);return;
        case A::mark:command(mark_id,&c);return;
        case A::skip:command(skip_id,&c);return;
        case A::undo:if((s.undo_is_official() || s.undo_part()==s.current()) && s.can_undo(now)) command(undo_id,&c);return;
        case A::toggle_overview:case A::close_overview:command(overview_id,&c);return;
        case A::next_part:command(next_id,&c);return;
        case A::prev_item:case A::next_item:command(a.kind==A::prev_item?prev_item_id:next_item_id,&c);return;
        case A::toggle_official_pins:command(official_id,&c);return;
        case A::toggle_other_parts:command(markers_id,&c);return;
        case A::cycle_auto_mark:
            if(permitted_auto_cycle) command(options.mode==AutoMarkMode::off?core_id:options.mode==AutoMarkMode::core?all_id:auto_id,&c);
            return;
        case A::set_filter:case A::cycle_filter:
            options.marker_filter=a.kind==A::set_filter?a.filter:next_filter(options.marker_filter);
            store();tick();return;
        case A::page_prev:case A::page_next: {
            if(!overview) return;
            int d=a.kind==A::page_prev?-1:1;
            if(a.part==0) {
                const hud::Board b(s);
                part_page=std::clamp((part_page<0?b.start/31:part_page)+d,0,int(catalog.parts.size()-1)/31);
            } else {
                const auto &items=s.navigation().pending();
                int pos=int(std::lower_bound(items.begin(),items.end(),s.navigation().index())-items.begin());
                item_page=std::clamp((item_page<0?pos/12:item_page)+d,0,std::max(0,int(items.size())-1)/12);
            }
            tick();return;
        }
        default:return;
        }
    }
    void choose_free(const Point *p,int part=-1,int index=-1) {
        clear_free();custom=p;custom_part=part;custom_index=index;custom_done=custom_state()==1;
        cue_until=0;pass_by.reset();
        pipeline->target(session->route(),-1,AutoMarkMode::off);
    }
    // World-map center is a selection origin only; it is never submitted
    // to the planner as a measured player pose.
    std::optional<gt_pose> nearest_origin(double now) const {
        if(options.demo || !visible || overview || !foreground(options) || menu_open ||
           pending_calibration || now<calibrate_until) return {};
        auto fix=pipeline->snapshot();
        auto st=pipeline->tracking_status(now).state;
        if(st==TrackingState::minimap && !fix.sleeping && fix.valid(now)) return fix.pose;
        if(st==TrackingState::world_map && fix.world.valid() && fix.world_fresh(now)) {
            auto p=fix.pose;p.x=fix.world.x;p.y=fix.world.y;p.layer=fix.world.layer;p.status=GT_GLOBAL;return p;
        }
        return {};
    }
    void command(int id,const HudClick *click=nullptr,bool from_detector=false) {
        auto now=seconds();
        auto &s=*session;
        auto &nav=s.navigation();
        auto rev=s.revision();
        int old_part=s.current(),previous=nav.index();
        if(id==find_roi_id && !options.demo) {
            visible=true;overview=false;pending_calibration=false;calibrate_until=0;locate_pending=true;
            notice(L"请切回游戏并保持小地图可见；识别失败不会更改旧框。");tick();return;
        }
        if(id==reset_roi_id && !options.demo) {
            locate_pending=false;pipeline->cancel_locator();options.boxes.map={};store();reset_surface();pending_calibration=true;
            notice(L"已恢复默认小地图框。");tick();return;
        }
        if(id==capture_visibility_id && !options.demo) {
            options.capture_view.toggle();store();tick();return;
        }
        if(id>=opacity_id && id<=autohide_id) {
            if(id==opacity_id) options.overlay_opacity=next_opacity(options.overlay_opacity);
            else if(id==autohide_id) options.auto_hide_menus=!options.auto_hide_menus;
            else options.hud_scale=id==scale85_id?85:id==scale115_id?115:100;
            store();tick();return;
        }
        if(id==near_mark_id) {
            if(options.demo || !visible || overview || menu_open || pending_calibration || now<calibrate_until ||
                !target || target!=foreground(options) || pipeline->tracking_status(now).state!=TrackingState::minimap) return;
            const auto f=pipeline->snapshot();if(!f.valid(now) || f.sleeping || f.world.valid() || f.world.pending) return;
            const auto candidate=markers->proximity(s,f.pose,custom,info.pixels_per_meter,options.show_official_pins,custom_part>=0);
            if(!candidate) {notice(L"附近没有可确认的同层未收集点位。");return;}
            if(candidate->point==custom || candidate->part>=0){command(mark_id);return;}
            if(!s.toggle_official(catalog.verified_map_sha256,candidate->point->id,0,s.revision(),now))return;
            chime(sound::Cue::mark);cue=Cue::official_marked;cue_until=now+4;tick();return;
        }
        if(id==nearest_id) {
            auto origin=nearest_origin(now);
            if(!origin) {clear_free();pipeline->target(s.route(),s.navigation().index(),overview?AutoMarkMode::off:options.mode);notice(L"需要可靠的小地图定位或已对齐的大地图。");return;}
            auto m=markers->nearest_uncollected(s,*origin,options.show_other_parts_markers,options.show_official_pins,options.marker_filter,graph.get());
            if(!m) {clear_free();pipeline->target(s.route(),s.navigation().index(),overview?AutoMarkMode::off:options.mode);notice(L"此层与当前筛选下没有未收集点位。");return;}
            if(graph && !graph->on_trail(*m->point,m->part)) notice(L"当前筛选下优先可接入的实录点；此目标离轨，仅提示方向。");
            if(m->part<0) {choose_free(m->point);tick();return;}
            clear_free();
            if(m->part!=s.current() && !s.select(m->part)) return;
            if(!s.jump(m->index)) return;
            closest_route=true;
        }
        if(id==end_free) clear_free();
        if(id==nav_auto || id==nav_gps || id==nav_video) {
            options.navigation_mode=id==nav_auto?NavigationMode::up_graph:id==nav_gps?NavigationMode::terrain_guess:NavigationMode::video;
            if(id==nav_video) clear_free();
            gps_goal=nullptr;store();
        }
        if(custom && !overview && id==skip_id) {notice(L"自由目标不写入路线跳过进度；可按 Alt 结束自由导航。");return;}
        if(custom && !overview && id==mark_id) {
            if(custom_part>=0 || custom_state()==1) {
                clear_free();pipeline->target(s.route(),s.navigation().index(),options.mode);tick();return;
            }
            if(!s.toggle_official(catalog.verified_map_sha256,custom->id,0,s.revision(),now)) return;
            clear_free();chime(sound::Cue::mark);cue=Cue::official_marked;cue_until=now+3.;
            pipeline->target(s.route(),s.navigation().index(),overview?AutoMarkMode::off:options.mode);tick();return;
        }
        if(click && click->action.kind==HudActionKind::toggle_item_done) {
            if(!s.toggle_pin(click->part,click->index,click->route_key,click->old_state,click->revision,now)) return;
            chime(click->old_state==1?sound::Cue::undo:s.at(click->part)->cleared()?sound::Cue::clear:sound::Cue::mark);
            cue_until=0;pass_by.reset();
        }
        if(click && click->action.kind==HudActionKind::jump_item) {
            if(click->old_state==1) {
                // A finished pin is a read-only destination. Never reset its row
                // or move the pending route cursor merely to calculate a path.
                if(overview || options.demo)return;
                choose_free(&catalog.parts[click->part].route->points[click->index],click->part,click->index);tick();return;
            }
            if(click->part!=s.current() && !s.select(click->part)) return;
            s.jump(click->index);
        }
        if((click && click->action.kind==HudActionKind::jump_item) ||
           (id>=pick_begin && id<pick_begin+256) || (id>=jump_begin && id<jump_begin+4096) ||
           id==next_id || id==prev_item_id || id==next_item_id ||
           (overview && (id==up_id || id==down_id || id==prev_page_id || id==next_page_id))) clear_free();
        if(id==quit_id) {PostQuitMessage(0);return;}
        if(id==diag_id){if(logged && !options.demo) show_diagnostics(owner,options.diag_log);return;}
        if(id==open_id && !options.demo) {
            reopen=choose_route();
            if(!reopen.empty()) PostQuitMessage(reopen_status);
            return;
        }
        if((id==import_id || id==export_id) && !options.demo) {
            bool save=id==export_id;
            auto file=choose(owner,save?Dialog::save:Dialog::restore);
            if(file.empty()) return;
            if(save) {
                auto msg=L"已备份 "+std::to_wstring(backup(file))+L" 个可用分集，包含 SHA-256 校验。";
                MessageBoxW(owner,msg.c_str(),title,MB_OK|MB_ICONINFORMATION);
                return;
            }
            if(MessageBoxW(owner,L"合并匹配的路线进度，以及同一地图能核实的官方点位进度。冲突保留本地状态；导入不能用 Alt+Z 撤销。继续？",
                           title,MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
            auto result=s.restore(file);
            MessageBoxW(owner,report_text(result).c_str(),title,MB_OK|MB_ICONINFORMATION);
            cue_until=0;pass_by.reset();
        }
        if(id==visible_id) visible=!visible;
        if(id==visible_id || id==overview_id || id==calibrate_id)
            edit.cancel((GetAsyncKeyState(VK_MENU)&0x8000)!=0);
        if(id==overview_id) {
            visible=true;overview=!overview;part_page=item_page=-1;
            calibrate_until=0;pending_calibration=false;
        }
        if(id==theme_id) {
            auto next=options.theme==Theme::itto?Theme::minimal:Theme::itto;
            auto icon=make_tray_icon(next);
            auto old=tray.hIcon;tray.hIcon=icon;tray.uFlags=NIF_ICON;
            if(!Shell_NotifyIconW(NIM_MODIFY,&tray)) {
                tray.hIcon=old;DestroyIcon(icon);
                throw std::runtime_error("cannot update tray icon");
            }
            DestroyIcon(old);options.theme=next;last_tray=-1;
        }
        if((id==auto_id || id==core_id || id==all_id) && !options.demo && catalog.auto_mark_allowed) {
            options.explicit_mode=true;options.mode=id==auto_id?AutoMarkMode::off:id==core_id?AutoMarkMode::core:AutoMarkMode::all;
            notice(options.mode==AutoMarkMode::off?L"已关闭自动标记。按 F9 标记。":
                   options.mode==AutoMarkMode::core?L"仅核心三类启用高置信标记。误标请在 4 秒内按 Alt+Z。":
                   L"全部自动标记为试验功能，仅用合成样本验证。误标请在 4 秒内按 Alt+Z。",true);
        }
        if(id==markers_id) options.show_other_parts_markers=!options.show_other_parts_markers;
        if(id==sound_id) options.sound_cue=!options.sound_cue;
        if(id==hide_id) options.hide_completed=!options.hide_completed;
        if(id==official_id) options.show_official_pins=!options.show_official_pins;
        if(id==theme_id || id==auto_id || id==core_id || id==all_id || id==markers_id || id==official_id || id==hide_id || id==sound_id) store();
        if(id==calibrate_id) {visible=true;overview=false;pending_calibration=true;}
        if(id==detail_id && previous>=0) {
            auto &p=s.route().points[previous];
            auto text=wide((p.hint.empty()?p.id:p.hint).c_str());
            auto heading=part_label(s.part().number)+L"  #"+std::to_wstring(previous+1)+
                         L"  "+std::wstring(kind_title(kind_of(p.kind)))+realm_label(p);
            MessageBoxW(owner,text.c_str(),heading.c_str(),MB_OK|MB_ICONINFORMATION);
        }
        if(id==next_id) {
            // After clearing a P, F7 always advances in catalog order. A
            // proximity suggestion must not leapfrog the advertised P.
            int next=s.f7_destination(nav.cleared()?-1:suggest(now));
            if(!s.select(next)) {
                bool missing=std::any_of(catalog.parts.begin(),catalog.parts.end(),
                                         [](auto &p){return !p.available();});
                notice(missing?L"没有其他可用的未清分集。部分分集缺少路线包或地图不匹配。":
                               L"没有其他未清分集。可按 F8 查看本集跳过的目标。");
            }
        }
        if(id>=pick_begin && id<pick_begin+256) s.select(id-pick_begin);
        if(id>=jump_begin && id<jump_begin+4096) s.jump(id-jump_begin);
        if(id==prev_item_id || id==next_item_id) s.step(id==prev_item_id?-1:1);
        if(overview && (id==up_id || id==down_id)) s.step(id==up_id?-1:1);
        if(overview && (id==prev_page_id || id==next_page_id) && nav.remaining()) {
            auto &items=nav.pending();
            int pos=int(std::lower_bound(items.begin(),items.end(),previous)-items.begin());
            s.jump(items[std::clamp(pos+(id==prev_page_id?-12:12),0,int(items.size())-1)]);
        }
        if((id>=done_begin && id<done_begin+256) || (id>=reset_begin && id<reset_begin+256)) {
            bool done=id<reset_begin;
            int i=id-(done?done_begin:reset_begin);
            if(!s.at(i)) return;
            auto message=part_label(catalog.parts[i].number)+(done?
                L" 的全部收集点（含跳过）都将标为已清。":L" 的全部收集点将重置为待收集。");
            message+=L"\n此批量操作不能用 Alt+Z 撤销。确认继续？";
            if(MessageBoxW(owner,message.c_str(),title,MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES) {
                if(s.bulk(i,done)) {cue_until=0;pass_by.reset();}
            }
        }
        if((id==mark_id || id==skip_id) && s.mark(id==mark_id?1:2,now)) {
            if(id==mark_id) chime(nav.cleared()?sound::Cue::clear:sound::Cue::mark);
            if(!click) overview=false;cue=id==mark_id?(from_detector?Cue::auto_marked:Cue::marked):Cue::skipped;
            cue_part=s.part().number;cue_remaining=nav.remaining();
            cue_ordinal=previous+1;cue_until=now+4.;pass_by.reset();
        }
        if(id==undo_id && s.undo_is_official()) {
            if(s.undo(now)) {
                if(custom && !custom_done && custom_state()==1) {
                    clear_free();pipeline->target(s.route(),s.navigation().index(),overview?AutoMarkMode::off:options.mode);
                }
                if(custom) custom_done=custom_state()==1;
                chime(sound::Cue::undo);cue=Cue::official_undo;cue_until=now+2.;tick();
            }
            return;
        }
        if(id==undo_id && s.undo(now)) {
            chime(sound::Cue::undo);
            overview=false;
            cue=Cue::undo;cue_ordinal=s.navigation().index()+1;cue_until=now+2.;
            pass_by.reset();
        }
        if(overview && s.navigation().index()<0 && s.navigation().remaining()) s.step(1);
        if(old_part!=s.current()) {
            overlay=std::make_unique<Overlay>(s.route());
            cue_until=0;pass_by.reset();
        }
        if(rev!=s.revision()) {
            item_page=-1;if(old_part!=s.current()) part_page=-1;
            if(previous!=s.navigation().index()) pass_by.reset();
            save_cursor();
            if(options.demo) demo.focus(s);
        }
        if(custom && !custom_done && custom_state()==1) clear_free();
        if(custom) custom_done=custom_state()==1;
        if(id!=nearest_id && (old_part!=s.current() || previous!=s.navigation().index())) closest_route=false;
        pipeline->target(s.route(),custom?-1:s.navigation().index(),(overview || custom)?AutoMarkMode::off:options.mode);
        tick();
    }
    void update_gps(View &v,const Fix &fix,double now) {
        auto *goal=custom?custom:leg.target();
        if(!gps_worker || !goal || (!custom && options.navigation_mode==NavigationMode::video)) {
            gps_goal=nullptr;return;
        }
        // Never treat a world registration or extrapolated frame as a player fix.
        std::optional<NavXY> live;
        if(!v.world.valid() && !fix.sleeping && fix.valid(now) &&
           (v.pose.status==GT_LOCAL || v.pose.status==GT_GLOBAL) && fix.pose.layer==goal->layer)
            live=NavXY{fix.pose.x,fix.pose.y};
        const auto ppm=v.ppm;
        if(!(ppm>0) || !std::isfinite(ppm)) return;
        // The tracker measures atlas XY/layer, not a shadow-realm identity.
        // Do not transplant a pose across realms merely because the target changed.
        if(goal->realm!=Realm::normal || goal->realm_index!=0) live.reset();
        v.gps=true;
        const auto *anchor=custom?nullptr:leg.anchor();
        const bool change=gps_goal!=goal || gps_anchor!=anchor || requested_mode!=options.navigation_mode ||
            gps_from.has_value()!=live.has_value();
        auto prior=change?nullptr:gps_worker->read();
        const auto moved=live && gps_from?std::hypot(live->x-gps_from->x,live->y-gps_from->y)/ppm:0.;
        // Do not recompute from a stationary off-path/teleport origin on
        // every redraw. Failures retry only after movement or target changes.
        bool reroute=moved>=10.;
        if(moved>1. && prior && !prior->teleport && !prior->path.empty())
            reroute=reroute || nav_deviation(prior->path,*live,ppm)>6.;
        if(change || (reroute && now-gps_requested>=.45)) {
            const bool same_walk=!change && prior && moved<=16. && !prior->teleport &&
                !prior->path.empty() && nav_deviation(prior->path,*live,ppm)<=6.;
            gps_from=live;gps_goal=goal;gps_anchor=anchor;gps_requested=now;
            std::optional<Waypoint> origin;
            if(live) origin=Waypoint{live->x,live->y,0.,fix.pose.layer};
            requested_mode=options.navigation_mode;
            gps_worker->submit(origin,*goal,custom?custom_part:session->current(),ppm,anchor,requested_mode,same_walk);
        }
        v.plan=gps_worker->read();
        if(!v.plan || v.plan->path.empty()) return;
        const auto &p=*v.plan;
        auto origin=(!p.teleport && live)?*live:p.path.front();
        if(metrics_plan==v.plan && metrics_origin==origin) {
            v.aim=metrics_aim;v.turn=metrics_turn;v.remaining_m=metrics_remaining;v.first_edge=metrics_first;v.first_point=metrics_point;return;
        }
        v.remaining_m=p.meters;v.first_edge=1;v.first_point=p.path.front();
        if(!p.teleport && live && p.path.size()>1) {
            double best=INFINITY,suffix=0.;
            for(size_t j=p.path.size()-1;j;--j) {
                const auto a=p.path[j-1],b=p.path[j];
                const double dx=b.x-a.x,dy=b.y-a.y,len=std::hypot(dx,dy);
                auto u=len>0?std::clamp(((live->x-a.x)*dx+(live->y-a.y)*dy)/(len*len),0.,1.):0.;
                auto d=std::hypot(live->x-a.x-u*dx,live->y-a.y-u*dy);
                if(d<best) {
                    v.remaining_m=(suffix+(1-u)*len)/ppm;best=d;
                    v.first_edge=j;v.first_point={a.x+u*dx,a.y+u*dy};
                }
                suffix+=len;
            }
        }
        // Look ahead only inside the current provenance run. A junction or
        // unverified terminal approach must never invent an upcoming verified turn.
        auto run=std::span<const NavXY>(p.path);
        if(p.source==TrailSource::recorded && v.first_edge<=p.provenance.size()) {
            size_t end=v.first_edge;
            auto k=p.provenance[end-1];
            while(end<p.provenance.size() && p.provenance[end]==k) ++end;
            run=run.subspan(v.first_edge-1,end-v.first_edge+2);
        }
        v.aim=nav_lookahead(run,origin,ppm);v.turn=nav_cue(run,origin,ppm);
        metrics_plan=v.plan;metrics_origin=origin;metrics_aim=v.aim;metrics_turn=v.turn;metrics_remaining=v.remaining_m;
        metrics_first=v.first_edge;metrics_point=v.first_point;
    }
    void adjust_timer(UINT interval) {
        if(tick_ms!=interval) {
            if(!SetTimer(owner,timer_id,interval,nullptr)) throw std::runtime_error("cannot create UI timer");
            tick_ms=interval;
        }
    }
    void reset_surface() {
        if(overlay) overlay->release();
        if(preview) preview->hide();
        if(pipeline) pipeline->activate(nullptr,{});
        proposal=-1;proposal_time=-1;pass_by.reset();next_render=0;
    }
    const wchar_t *waiting() const {
        if(options.demo) return L"合成演示 · 请切回练习场。练习进度单独保存。";
        if(!options.title.empty()) return L"等待指定窗口切到前台，定位成功后显示路线。";
        return options.theme==Theme::itto?L"阿丑在等你！切回原神，看到小地图就开始找路。":
               L"等待原神切到前台，定位成功后显示路线。";
    }
    void tray_state(GuideHealth guide) {
        const int state=int(guide);
        if(state==last_tray) return;
        const wchar_t *line=guide==GuideHealth::away?waiting():guide_words(guide).tip;
        tray.uFlags=NIF_TIP;
        std::swprintf(tray.szTip,std::size(tray.szTip),L"TeyvatGuide · %ls",line);
        if(Shell_NotifyIconW(NIM_MODIFY,&tray)) last_tray=state;
    }
    void preview_tick() {
        HWND game=foreground(options);
        RECT rc{};
        bool shown=game && GetClientRect(game,&rc);
        if(shown) {
            auto layout=hud_layout(rc.right,rc.bottom,options.boxes);
            shown=preview->show(game,layout);
        }
        if(!shown) preview->hide();
        adjust_timer(shown?50:250);
        if(preview_clock.update(seconds(),shown)) PostQuitMessage(0);
    }
    bool requested_stop() const {
        return stop_event && WaitForSingleObject(stop_event.get(),0)==WAIT_OBJECT_0;
    }
    void tick() {
        if(requested_stop()) {PostQuitMessage(0);return;}
        if(preview) {preview_tick();return;}
        if(menu_open) return;
        auto game=foreground(options);
        if(game && (!IsWindowVisible(game) || IsIconic(game))) game=nullptr;
        if(game!=target) {
            overlay->hide();
            if(target) edit.cancel((GetAsyncKeyState(VK_MENU)&0x8000)!=0);
            levels=capture_elevation(game);
            lost_since=-1;target=game; hotkeys(game!=nullptr);
            if(!game) calibrate_until=0;
        }
        overview_keys(game && visible && overview);
        if(!game || !visible || seconds()<next_render) {
            tray_state(!visible?GuideHealth::paused:!game?GuideHealth::away:GuideHealth::overlay_recovering);
            pipeline->activate(nullptr,{});pass_by.reset();
            overlay->hide();
            if(!options.demo) {
                live_diag::Sample idle;idle.elev_self=levels.self;
                idle.mini_status=idle.big_status="waiting";
                logged=logger.record(GetTickCount64(),idle) || logged;
            }
            adjust_timer(250);return;
        }
        RECT rc{};
        if(!GetClientRect(game,&rc)) {reset_surface();return;}
        auto mon=MonitorFromWindow(game,MONITOR_DEFAULTTONEAREST);
        auto next_dpi=GetDpiForWindow(game);
        if(mon!=monitor || next_dpi!=dpi || client_w!=rc.right || client_h!=rc.bottom) {
            reset_surface();
            monitor=mon;dpi=next_dpi;client_w=rc.right;client_h=rc.bottom;
        }
        Layout boxes;
        try {
            auto preferred=options.boxes;
            if((locate_pending || pipeline->locator_busy()) && !preferred.map.fits(rc.right,rc.bottom)) preferred.map={};
            boxes=hud_layout(rc.right,rc.bottom,preferred);bad_layout=false;
        }
        catch(const std::exception &) {
            if(!bad_layout) notice(L"采集框超出了游戏窗口，请重新校准小地图和提示框。",true);
            bad_layout=true;tray_state(GuideHealth::layout_invalid);
            pipeline->activate(nullptr,{});overlay->hide();adjust_timer(500);return;
        }
        auto now=seconds();
        if(pending_calibration) {calibrate_until=now+5;pending_calibration=false;}
        bool calibrating=now<calibrate_until;
        // Capture is deliberately paused on the board; neither it nor ROI outlines
        // may be captured as fresh map, prompt, star or reward evidence.
        pipeline->activate(calibrating || overview?nullptr:game,boxes);
        if(locate_pending && !overview && !calibrating) {
            locate_pending=false;
            if(!pipeline->request_locator(game)) notice(L"当前无法安全采集小地图，保留旧框。",true);
        }
        if(auto result=pipeline->take_locator(game,rc.right,rc.bottom)) {
            if(result->w>0) {
                options.boxes.map=*result;store();calibrate_until=now+2;pending_calibration=false;
                wchar_t summary[144]{};
                std::swprintf(summary,std::size(summary),L"小地图已自动校准 (%d,%d,%d,%d)，绿框预览 2 秒。",
                    result->x,result->y,result->w,result->h);
                notice(summary);tick();return;
            }
            notice(L"未确认小地图。请回到大世界确认蓝箭头可见，旧框未改。",true);
        }
        auto fix=pipeline->snapshot();
        const auto state=pipeline->tracking_status(now);
        const auto d=pipeline->capture_diagnostic();
        const auto capture=d.health;
        const bool capture_problem=capture==CaptureHealth::denied || capture==CaptureHealth::failed;
        if((capture_problem || capture==CaptureHealth::elevated_fallback) && capture!=last_capture_health) {
            constexpr const wchar_t *stages[]{L"未分类",L"窗口采集保护",L"客户区",L"权限级别",L"WGC 启动",
                L"WGC 帧",L"DXGI 启动",L"DXGI 帧",L"GDI 帧",L"内容被遮蔽"};
            constexpr const wchar_t *backends[]{L"自动",L"WGC",L"DXGI",L"GDI"};
            wchar_t detail[230]{};
            const auto *diagnosis=d.phase==CapturePhase::elevation
                ?L"原神与助手权限级别不同；可在启动页手动选择同权限。"
                :d.phase==CapturePhase::affinity || d.phase==CapturePhase::masked
                ?L"无法确认窗口内容允许采集；不会尝试绕过。"
                :guide_words(capture==CaptureHealth::denied?GuideHealth::frame_denied:
                    capture==CaptureHealth::failed?GuideHealth::frame_failed:GuideHealth::elevated_fallback).tip;
            std::swprintf(detail,std::size(detail),L"%ls（%ls · %ls · 0x%08lX）",diagnosis,
                backends[std::clamp(int(state.backend),0,3)],stages[std::clamp(int(d.phase),0,9)],
                static_cast<unsigned long>(d.code));
            notice(detail,capture_problem);
        }
        last_capture_health=capture;
        const bool world_fresh=!capture_problem && fix.world_fresh(now);
        adjust_timer(fix.valid(now) || world_fresh?16:65);
        auto &nav=session->navigation();
        View v{game,boxes,fix.extrapolate(now),nav.index(),info.pixels_per_meter,
               calibrating,session->can_undo(now),options.mode!=AutoMarkMode::off,pipeline->backend()};
        v.allow_capture=!calibrating && !overview && GetForegroundWindow()==game &&
            !exclude_live_visual(options.backend,state.backend,v.backend,state.frame_age,d,options.capture_view.enabled());
        v.show_other_parts_markers=options.show_other_parts_markers;
        v.capture_eligible=options.backend==Backend::wgc || options.backend==Backend::automatic;
        v.show_part_chain=options.show_part_chain;v.capture_preference=options.capture_view.enabled();
        v.show_official_pins=options.show_official_pins;v.official_total=official_total;v.hide_completed=options.hide_completed;v.sound_cue=options.sound_cue;
        if(world_fresh && (fix.world.pending || (fix.world.width==rc.right && fix.world.height==rc.bottom)))
        {
            v.measured_world=fix.world;
            v.world=fix.world_held || fix.heartbeat>=fix.time?fix.world:fix.world.extrapolate(now);
        }
        if(capture_problem || v.world.valid() || v.world.pending) v.pose.status=GT_LOST;
        auto health=[&] {
            if(capture_problem) return capture==CaptureHealth::denied?GuideHealth::frame_denied:GuideHealth::frame_failed;
            if(v.world.pending) return GuideHealth::world_pending;
            if(v.world.valid()) return GuideHealth::world;
            switch(state.state) {
            case TrackingState::awaiting_capture: return GuideHealth::awaiting_frame;
            case TrackingState::capture_waiting: return GuideHealth::frame_waiting;
            case TrackingState::capture_recovering: return GuideHealth::frame_recovering;
            case TrackingState::capture_denied: return GuideHealth::frame_denied;
            case TrackingState::capture_failed: return GuideHealth::frame_failed;
            case TrackingState::low_detail: return GuideHealth::low_detail;
            case TrackingState::unconfirmed: return GuideHealth::unconfirmed;
            case TrackingState::minimap: return GuideHealth::minimap;
            default: return capture==CaptureHealth::elevated_fallback?GuideHealth::elevated_fallback:GuideHealth::checking;
            }
        }();
        v.guide=guide_health(health,{true,true,options.demo,calibrating,overview,false,false,
            v.pose.status==GT_GLOBAL || v.pose.status==GT_LOCAL,v.world.valid()});
        tray_state(v.guide);
        v.marker_filter=options.marker_filter;v.can_auto=permitted_auto_cycle;
        v.part_page=part_page;v.item_page=item_page;
        const bool physical_alt=(GetAsyncKeyState(VK_MENU)&0x8000)!=0;
        v.alt_held=!overview && !calibrating && physical_alt;
        const bool escape=(GetAsyncKeyState(VK_ESCAPE)&0x8000)!=0;
        const bool controls=edit.update(!overview && !calibrating,physical_alt,escape);
        v.edit_mode=controls || (!overview && !calibrating && !escape && !edit.suppressed && overlay->finishing());
        v.escape=escape;v.world_held=fix.world_held;v.pinned=edit.pinned;v.pin_pass=pin_pass;v.opacity=options.overlay_opacity;v.hud_scale=options.hud_scale;
        const bool no_lock=!v.world.pending && !v.world.valid() && !fix.valid(now);
        const bool problem=capture_problem || capture==CaptureHealth::elevated_fallback || (levels.self==0 && levels.game==1) ||
            state.state==TrackingState::capture_waiting || state.state==TrackingState::awaiting_capture ||
            state.state==TrackingState::capture_recovering || d.phase==CapturePhase::geometry || pipeline->locator_busy();
        if(!no_lock || problem || calibrating || overview || options.demo) lost_since=-1.;
        else if(lost_since<0) lost_since=now;
        v.collapsed=lost_since>=0 && context_hidden(options.auto_hide_menus,now-lost_since,v.edit_mode,v.pinned,overview,calibrating,problem);
        if(!options.demo && !calibrating && !overview && !capture_problem && !fix.sleeping && !v.world.valid() &&
           !v.world.pending && state.state==TrackingState::minimap && fix.valid(now)) {
            auto candidate=markers->proximity(*session,fix.pose,custom,info.pixels_per_meter,options.show_official_pins,custom_part>=0);
            v.near_mark=candidate && candidate->distance2<=std::pow(18.*info.pixels_per_meter,2);
        }
        auto measured=target_for(session->route(),nav.index(),fix.pose,info.pixels_per_meter);
        v.auto_armed=!custom && !options.demo && !overview && !calibrating && !capture_problem && !world_fresh &&
            !fix.sleeping && state.state==TrackingState::minimap && auto_fix(fix,now) &&
            CaptureIntent{nav.index(),options.mode!=AutoMarkMode::off,0,options.mode}.wants_aux(measured) &&
            pipeline->auxiliary_armed(session->route(),nav.index(),fix,now);
        constexpr const wchar_t *backend_labels[]{L"待连",L"WGC",L"DXGI",L"GDI"};
        constexpr const wchar_t *stage_labels[]{L"等待",L"采集保护",L"窗口遮挡/几何",L"权限",L"WGC 启动",L"WGC 帧",
            L"DXGI 启动",L"DXGI 帧",L"GDI 帧",L"内容保护"};
        const bool mismatch=levels.self==0 && levels.game==1;
        v.amber=capture_problem || mismatch || capture==CaptureHealth::elevated_fallback;
        v.status_tip=guide_words(v.guide).title;
        if(d.phase==CapturePhase::affinity || d.phase==CapturePhase::masked) v.status_tip=L"采集保护 · 不会绕过";
        else if(mismatch && v.guide!=GuideHealth::minimap && v.guide!=GuideHealth::world)
            v.status_tip=L"权限不同 · 请在启动页手动以管理员启动";
        else if(d.phase==CapturePhase::geometry) v.status_tip=L"采集区被遮挡或变化 · 正在重试";
        else if(v.guide==GuideHealth::unconfirmed || v.guide==GuideHealth::low_detail || v.guide==GuideHealth::checking)
            v.status_tip=L"正在识别小地图 · 可打开游戏大地图辅助定位";
        else if(v.guide==GuideHealth::frame_waiting || v.guide==GuideHealth::awaiting_frame)
            v.status_tip=L"等待画面 · 保持游戏前台，试无边框";
        if(v.edit_mode || v.alt_held || capture_problem || mismatch ||
           (v.guide!=GuideHealth::minimap && v.guide!=GuideHealth::world && !options.demo)) {
            wchar_t line[164]{};
            std::swprintf(line,std::size(line),L"%ls · %ls · 0x%08lX\n客户区 %ld×%ld · ROI %d,%d,%d,%d",
                backend_labels[std::clamp(int(state.backend),0,3)],stage_labels[std::clamp(int(d.phase),0,9)],
                static_cast<unsigned long>(d.code),rc.right,rc.bottom,boxes.map.x,boxes.map.y,boxes.map.w,boxes.map.h);
            v.telemetry=line;
        }
        v.mode=options.mode;v.demo=options.demo;v.session=session.get();v.revision=session->revision();v.overview=overview;
        v.theme=options.theme;v.view_yaw=fix.view_yaw;v.view_confidence=fix.view_confidence;
        v.sleeping=fix.sleeping;v.phase=int(std::fmod(now*12.,16.));
        v.completed=nav.completed();v.skipped=nav.skipped();
        if(!custom && !capture_problem && !world_fresh && fix.valid(now) && fix.pose.score>=.75 && !calibrating && !overview) {
            auto t=target_for(session->route(),nav.index(),fix.pose,info.pixels_per_meter);
            if(pass_by.update(t,fix.time) && now>=cue_until) {cue=Cue::pass;cue_until=now+3.;}
            if(proposal_time!=fix.time || proposal_revision!=v.revision) {
                proposal=session->suggest(fix,now,info.pixels_per_meter);
                proposal_time=fix.time;proposal_revision=v.revision;
            }
            v.proposal=proposal;
        } else {pass_by.reset();proposal_time=-1;}
        // State changes select a new bounded leg immediately, including
        // manual skip, undo and overview jumps. No detector gate is changed.
        leg.refresh(*session);
        if(!calibrating && !overview && !capture_problem && !world_fresh)
            teleport.update(session->route(),leg,fix,now,info.pixels_per_meter);
        v.leg=&leg;v.markers=markers.get();v.graph=graph.get();
        v.navigation_mode=options.navigation_mode;v.custom=custom;v.custom_part=custom_part;v.custom_index=custom_index;
        v.can_nearest=!options.demo && !capture_problem && (v.world.valid() || (state.state==TrackingState::minimap && fix.valid(now) && !fix.sleeping));
        if(!calibrating && !overview && !capture_problem && !v.world.pending) update_gps(v,fix,now);

        v.feedback={now<cue_until?cue:Cue::none,cue_ordinal,!v.gps && !custom && teleport.requested()};
        v.cue_part=cue_part;v.cue_remaining=cue_remaining;
        try {
            overlay->show(v);
            if(!options.demo) {
                constexpr const char *back[]{"auto","wgc","dxgi","gdi"};
                constexpr const char *healths[]{"ok","elevated_fallback","denied","failed"};
                constexpr const char *phases[]{"none","affinity","geometry","elevation","wgc_start","wgc_frame","dxgi_start","dxgi_frame","gdi_frame","masked"};
                live_diag::Sample sample;
                sample.fg_w=rc.right;sample.fg_h=rc.bottom;sample.elev_self=levels.self;sample.elev_game=levels.game;
                sample.backend=back[int(state.backend)];sample.health=healths[int(d.health)];sample.phase=phases[int(d.phase)];
                sample.hr=std::uint32_t(d.code);
                auto box=boxes.map;sample.roi_x=box.x;sample.roi_y=box.y;sample.roi_w=box.w;sample.roi_h=box.h;
                bool mini=v.guide==GuideHealth::minimap,world=v.guide==GuideHealth::world;
                sample.mini_status=mini?"locked":capture_problem?"lost":state.frame_age<0?"waiting":"pending";
                sample.big_status=world?"locked":v.world.pending?"pending":capture_problem?"lost":"waiting";
                if(mini){sample.mini_score=fix.pose.score;sample.mini_x=int(std::lround(fix.pose.x));sample.mini_y=int(std::lround(fix.pose.y));}
                if(world){sample.big_score=v.world.score;sample.big_x=int(std::lround(v.world.x));sample.big_y=int(std::lround(v.world.y));}
                const auto stats=overlay->diagnostics();sample.shown_p=stats.p;sample.shown_c=stats.c;sample.shown_k=stats.k;sample.shown_w=stats.w;
                sample.clicks_ok=stats.ok;sample.clicks_drop=stats.drop;sample.alt=v.alt_held;sample.pin=v.pinned;
                logged=logger.record(GetTickCount64(),sample) || logged;
            }
            if(auto click=overlay->take_click()) hud_command(*click,v);
        }
        catch(const std::exception &) {
            reset_surface();
            notice(L"暂时无法显示引导，稍后会再试。请检查游戏是否为无边框模式。",true);
            next_render=now+3;
        }
    }
    LRESULT dispatch(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        switch(msg) {
        case world_wake_message: if(pipeline && pipeline->consume_world_wake()) tick(); return 0;
        case WM_TIMER: if(pipeline || preview) tick(); return 0;
        case WM_HOTKEY:
            if(pipeline && foreground(options) && (visible || wp==visible_id)) command(int(wp));
            return 0;
        case tray_message:
            if(lp==WM_RBUTTONUP || lp==WM_CONTEXTMENU) menu();
            if(lp==WM_LBUTTONDBLCLK) {
                if(preview) PostQuitMessage(0);else command(visible_id);
            }
            return 0;
        case mark_message:
            if(!custom && visible && !menu_open && !overview && pipeline && foreground(options) && options.mode!=AutoMarkMode::off &&
               session->navigation().index()==int(wp)) {
                auto fix=pipeline->confirmed_fix(session->route(),int(wp),std::uint64_t(lp));
                if(auto_fix(fix,seconds()) &&
                   target_for(session->route(),int(wp),fix.pose,info.pixels_per_meter).valid()) command(mark_id,nullptr,true);
            }
            return 0;
        case warning_message:
            if(wp==1) notice(L"系统或目标窗口拒绝采集，已停止。请检查窗口状态。",true);
            else if(wp==2) notice(L"采集失败，请检查窗口模式、显示器与后端设置。",true);
            else {visible=false;notice(L"后台处理异常，已暂停。请重启并确认地图文件。",true);}
            return 0;
        case WM_CLOSE: PostQuitMessage(0);return 0;
        case WM_DISPLAYCHANGE: case WM_DPICHANGED: reset_surface();return 0;
        default: return DefWindowProcW(w,msg,wp,lp);
        }
    }
    static LRESULT CALLBACK handle(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        if(msg==WM_NCCREATE) {
            auto create=reinterpret_cast<CREATESTRUCTW *>(lp);
            SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto app=reinterpret_cast<App *>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(!app) return DefWindowProcW(w,msg,wp,lp);
        try {return app->dispatch(w,msg,wp,lp);}
        catch(const std::exception &e) {
            if(app->preview) {KillTimer(w,timer_id);app->preview->hide();PostQuitMessage(1);}
            MessageBoxW(w,wide(e.what()).c_str(),title,MB_OK|MB_ICONERROR);return 0;
        }
    }
    int run() {
        if(options.batch()) return batch_run();
        if(requested_stop()) return 0;
        if(options.demo) options.demo_hwnd=demo.start(catalog.folder,*session);
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"TeyvatGuide.Host.v1";wc.lpfnWndProc=handle;
        if(!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) throw std::runtime_error("cannot register companion");
        owner=CreateWindowExW(WS_EX_TOOLWINDOW,wc.lpszClassName,title,WS_POPUP,0,0,0,0,
                              nullptr,nullptr,wc.hInstance,this);
        if(!owner) throw std::runtime_error("cannot create tray host");
        if(!preview) {
            pipeline=std::make_unique<Pipeline>(owner,options,session->route(),info.pixels_per_meter);
            pipeline->target(session->route(),session->navigation().index(),options.mode);
        }
        tray.cbSize=sizeof(tray);
        tray.hWnd=owner;tray.uID=1;
        tray.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE;
        tray.uCallbackMessage=tray_message;
        tray.hIcon=make_tray_icon(options.theme);
        std::swprintf(tray.szTip,std::size(tray.szTip),L"TeyvatGuide · %ls",
                      preview?L"采集框预览 · 右键退出":L"准备出发 · F8 查看手账");
        if(!Shell_NotifyIconW(NIM_ADD,&tray)) throw std::runtime_error("cannot create tray icon");
        if(preview) notice(L"切到目标窗口后显示 5 秒采集框，仅预览、不采集。右键托盘可提前退出。");
        else if(options.demo)
            notice(L"当前是合成演示，不是正式路线。切回练习场按 F8 查看手账，演示进度独立保存。");
        else if(!foreground(options)) {
            // One startup notification; later focus changes update only
            // NIF_TIP. Never turn the periodic waiting tick into balloons.
            const bool game=options.title.empty() || options.title==L"原神" ||
                            options.title==L"Genshin Impact";
            auto text=game?ready_message(session->part().number):std::wstring(waiting());
            if(options.mode!=AutoMarkMode::off) text+=L"\n已选试验性自动标记，误标后 4 秒内按 Alt+Z。";
            notice(text.c_str());
        }
        else if(!catalog.auto_mark_allowed) notice(L"这份路线尚未核对，请对照画面，用 F9 手动标记。");
        else notice(options.mode!=AutoMarkMode::off?L"试验性自动标记已开启。右键托盘可关闭；误标后 4 秒内按 Alt+Z。":
               L"F7 换集，F8 手账，F9 标记，F10 跳过，F11 隐藏或恢复。");
        if(!preview) store();
        if(session && session->migration().versions) {
            auto msg=L"路线换版："+report_text(session->migration());
            notice(msg.c_str(),session->migration().conflicts!=0);
        }
        if(!preview) save_cursor();
        if(official_invalid) notice(L"官方参考点未加载：文件格式、坐标或地图摘要不匹配。不影响路线与进度。",true);
        tick();
        MSG message{};
        while(GetMessageW(&message,nullptr,0,0)>0) {
            TranslateMessage(&message);DispatchMessageW(&message);
        }
        return int(message.wParam);
    }
};
} // namespace
} // namespace tg

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int code=0;bool batch=false;
    try {
        int argc=0;
        auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
        if(!argv) throw std::runtime_error("cannot read command line");
        std::unique_ptr<wchar_t *,decltype(&LocalFree)> arguments(argv,LocalFree);
        for(int i=1;i<argc;++i) {
            std::wstring_view arg=argv[i];
            if(arg==L"--import-progress" || arg==L"--export-progress" || arg.starts_with(L"--r4-") || arg.starts_with(L"--r5-") || arg==L"--r11-reset-official") batch=true;
        }
        // The r4 prefix keeps an older guide in its non-interactive batch path.
        // Resolve the same writable-location policy as the saver (transient create/delete probe only).
        if(argc>=2 && std::wstring_view(argv[1])==L"--r4-display-status") {
            batch=true;
            if(argc!=2) throw std::invalid_argument("display status accepts no arguments");
            auto display=tg::load_config(tg::default_config());
            tg::write_pipe(STD_OUTPUT_HANDLE,tg::display_status_json(display));
            if(SUCCEEDED(hr)) CoUninitialize();
            return 0;
        }
        const bool legacy=argc>=2 && std::wstring_view(argv[1])==L"--r7-save-markers";
        const bool r8=argc>=2 && std::wstring_view(argv[1])==L"--r8-save-prefs";
        const bool r9=argc>=2 && std::wstring_view(argv[1])==L"--r9-save-filter";
        const bool r12=argc>=2 && std::wstring_view(argv[1])==L"--r12-save-navigation";
        const bool r15=argc>=2 && std::wstring_view(argv[1])==L"--r15-save-display";
        tg::DisplayArgs display;const bool set_markers=legacy || r8 || r9 || r12 || r15;
        tg::NavigationMode navigation_mode{};
        tg::MarkerFilter filter=tg::MarkerFilter::all;
        std::optional<bool> other,official,hide,sound;
        if(set_markers) {
            batch=true;
            if(r15){std::vector<std::wstring_view> args(argv+2,argv+argc);display=tg::display_args(args);}
            else if(r12) {
                if(argc!=3) throw std::invalid_argument("--r12-save-navigation takes one mode");
                navigation_mode=tg::nav_arg(argv[2]);
            } else if(r9) {
                if(argc!=3) throw std::invalid_argument("--r9-save-filter accepts a single filter");
                filter=tg::filter_arg(argv[2]);
            } else if(legacy) {
                if(argc!=3) throw std::invalid_argument("--r7-save-markers on|off takes no other arguments");
                other=tg::marker_choice(argv[2]);
            } else {
                if(argc!=4 && argc!=6 && argc!=8 && argc!=10) throw std::invalid_argument("specify one to four on/off preferences");
                for(int i=2;i<argc;i+=2) {
                    std::wstring_view name=argv[i];
                    auto &dest=name==L"--sound-cue"?sound:name==L"--hide-completed"?hide:name==L"--show-official-pins"?official:other;
                    if((name!=L"--show-official-pins" && name!=L"--show-other-parts-markers" && name!=L"--hide-completed" && name!=L"--sound-cue") || dest)
                        throw std::invalid_argument("invalid or duplicate --r8-save-prefs switch");
                    dest=tg::marker_choice(argv[i+1]);
                }
            }
        }
        auto options=set_markers?std::optional<tg::LiveSettings>{}:tg::parse(argc,argv,batch);
        // A writer/GUI holds the lease for its whole lifetime. Never send
        // modification commands to another window or kill another process.
        // Read-only status and list calls can coexist with the active HUD.
        std::unique_ptr<void,decltype(&CloseHandle)> lease(nullptr,CloseHandle);
        if(set_markers || (options && (options->save_auto_only || !options->query()))) {
            auto name=(!set_markers && options->demo)?L"Local\\TeyvatGuide.R4.Demo":L"Local\\TeyvatGuide.R4.Live";
            SetLastError(ERROR_SUCCESS);
            HANDLE h=CreateMutexW(nullptr,FALSE,name);
            auto error=GetLastError();
            lease.reset(h);
            if(!h || error==ERROR_ALREADY_EXISTS)
                throw std::runtime_error("助手已在运行或进度正在写入。请先从托盘退出对应模式，再重试。");
        }
        // Native owns all config writes. The launcher has only this one
        // boolean capability: never accept a filename or a mode here.
        if(r15) tg::save_display_preferences(tg::default_config(),display.opacity,display.scale,display.hide,display.chain,display.capture);
        else if(r12) tg::save_navigation_mode_preference(tg::default_config(),navigation_mode);
        else if(r9) tg::save_filter_preference(tg::default_config(),filter);
        else if(set_markers) tg::save_r8_preferences(tg::default_config(),other,official,hide,sound);
        while(options) {
            auto app=std::make_unique<tg::App>(*options);
            code=app->run();
            if(code!=tg::reopen_status || app->reopen.empty()) break;
            code=0;options=app->options;options->route=app->reopen;
            options->map.clear();options->part=0;
            options->mode=tg::AutoMarkMode::off;options->explicit_mode=false;options->expected_auto_scope.clear();
            tg::resolve_package(*options,tg::exe_folder(),tg::default_progress().parent_path(),false);
        }
    } catch(const std::exception &e) {
        if(batch) tg::write_pipe(STD_ERROR_HANDLE,std::string(e.what())+"\n");
        else MessageBoxW(nullptr,tg::wide(e.what()).c_str(),L"TeyvatGuide",MB_OK|MB_ICONERROR);
        code=1;
    }
    if(SUCCEEDED(hr)) CoUninitialize();
    return code;
}
