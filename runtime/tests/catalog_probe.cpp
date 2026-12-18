// Portable harness for the exact native option decoder, resolver, map checks &
// progress commands. Intentionally not installed with the Windows product.
#include "storage/catalog.hpp"
#include "storage/config.hpp"
#include "app/nav_args.hpp"
#include "app/display_args.hpp"
#include <cstdlib>
#include <iostream>
namespace fs=std::filesystem;
#ifdef _WIN32
int wmain(int argc,wchar_t **argv)
#else
int main(int argc,char **argv)
#endif
try {
    tg::PackageRequest r;bool save_auto=false;std::string expected,mode;
    for(int i=1;i<argc;++i) {
#ifdef _WIN32
        std::wstring flag=argv[i];
#else
        std::string op=argv[i];std::wstring flag(op.begin(),op.end());
#endif
        if(flag==L"--r4-display-status" && i==1 && argc==2) {
            auto dir=std::getenv("TG_R4_PROBE_CONFIG");
            if(!dir || !*dir) throw std::invalid_argument("missing isolated config directory");
            std::cout<<tg::display_status_json(tg::load_config(fs::path(dir)/"config.json"));
            return 0;
        }
        if(flag==L"--r15-save-display" && i==1) {
            auto dir=std::getenv("TG_R4_PROBE_CONFIG");
            if(!dir || !*dir) throw std::invalid_argument("missing isolated config directory");
            std::vector<std::wstring> words;
            for(int n=2;n<argc;++n) words.push_back(fs::path(argv[n]).wstring());
            std::vector<std::wstring_view> views(words.begin(),words.end());
            auto opts=tg::display_args(views);
            tg::save_display_preferences(fs::path(dir)/"config.json",opts.opacity,opts.scale,opts.hide,opts.chain,opts.capture);
            return 0;
        }
        if(flag==L"--r12-save-navigation" && i==1 && argc==3) {
            auto dir=std::getenv("TG_R4_PROBE_CONFIG");
            if(!dir || !*dir) throw std::invalid_argument("missing isolated config directory");
            tg::save_navigation_mode_preference(fs::path(dir)/"config.json",tg::nav_arg(fs::path(argv[2]).wstring()));
            return 0;
        }
        if(flag==L"--r7-save-markers" && i==1 && argc==3) {
            auto local=std::getenv("TG_R4_PROBE_LOCAL");
            if(!local || !*local) throw std::invalid_argument("missing isolated settings directory");
            tg::save_marker_preference(fs::path(local)/"config.json",
                                       tg::marker_choice(fs::path(argv[2]).wstring()));
            return 0;
        }
        if(flag==L"--r4-r16-save-auto" && !r.command()) {
            r.action=tg::CatalogAction::status;save_auto=true;continue;
        }
        if((flag==L"--auto-mark-mode" || flag==L"--expect-auto-set") && i+1<argc) {
            auto &out=flag==L"--auto-mark-mode"?mode:expected;
            if(!out.empty()) throw std::invalid_argument("duplicate auto option");
            out=fs::path(argv[++i]).string();continue;
        }
        if(!r.consume(flag,[&] {
            if(++i>=argc) throw std::invalid_argument("missing argument");
#ifdef _WIN32
            return std::wstring(argv[i]);
#else
            return std::string(argv[i]);
#endif
        })) throw std::invalid_argument("unknown option");
    }
    auto base=fs::absolute(argv[0]).parent_path();
    auto local=std::getenv("TG_R4_PROBE_LOCAL");
    tg::resolve_package(r,base,local?fs::path(local):base/"probe-state");
    gt_map_info info{};
    auto s=tg::open_catalog(r,info);
    auto isolated=std::getenv("TG_R4_PROBE_CONFIG");
    if(save_auto) {
        if(!isolated || !*isolated || r.demo || r.route.empty()) throw std::invalid_argument("missing explicit isolated settings");
        std::cout<<tg::save_catalog_auto(fs::path(isolated)/"config.json",s,expected,tg::parse_mode(mode))<<"\n";
        return 0;
    }
    if(isolated && *isolated && s.auto_mark_allowed)
        r.saved_auto_for_status=tg::mode_name(tg::read_auto_choice(fs::path(isolated)/"config.json",s.auto_scope));
    // The test-only normal launch reports selection without opening a GUI.
    if(!r.command()) r.action=tg::CatalogAction::status;
    std::cout<<tg::catalog_command(r,s)<<'\n';
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
