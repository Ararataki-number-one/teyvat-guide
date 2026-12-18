#pragma once
#include "series.hpp"
#include <stdexcept>
#include <string_view>

namespace tg {
enum class CatalogAction { none, status, list, complete, reset, item, reset_official };
// Shared Windows/portable option parser; part is the manifest's positive P number,
// never a zero-based position in a sorted array.
struct PackageRequest {
    std::filesystem::path route,map,progress;
    bool demo{},bundled_real{};
    gt_map_info verified_map_info{}; // populated by open_catalog; never supplied by the launcher
    int part{};
    std::string saved_auto_for_status{"off"}; // supplied by native status, not parsed from user input
    std::string expected_route,expected_map,expected_bvid,expected_official_revision;
    int ordinal{}, value{-1};
    CatalogAction action{};
    bool query() const {return action==CatalogAction::status || action==CatalogAction::list;}
    bool command() const {return action!=CatalogAction::none;}
    bool mutates() const {return command() && !query();}
    bool pinned_edit() const {return action==CatalogAction::item || action==CatalogAction::reset;}
    template<typename Next>
    bool consume(std::wstring_view arg,Next next) {
        auto path=[&](std::filesystem::path &to) {
            auto s=next();
            if(!to.empty() || s.empty()) throw std::invalid_argument("missing or duplicate package path");
            to=std::filesystem::path(s);
        };
        auto positive=[&] {
            auto s=next();
            int number=0;
            for(auto c:s) {
                if(c<L'0' || c>L'9' || number>(INT32_MAX-int(c-L'0'))/10)
                    throw std::invalid_argument("expected positive integer");
                number=number*10+int(c-L'0');
            }
            if(!number) throw std::invalid_argument("number must be positive");
            return number;
        };
        auto target=[&] {
            if(part) throw std::invalid_argument("choose a single part");
            part=positive();
        };
        auto op=[&](CatalogAction value) {
            if(command() || part) throw std::invalid_argument("choose only one package command");
            action=value;
        };
        if(arg==L"--series" || arg==L"--route") path(route);
        else if(arg==L"--progress") path(progress);
        else if(arg==L"--map") path(map);
        else if(arg==L"--demo") demo=true;
        else if(arg==L"--expect-bvid") {
            auto id=next();if(!expected_bvid.empty() || id.size()!=12 || id[0]!='B' || id[1]!='V')
                throw std::invalid_argument("expected one BV identifier");
            for(auto c:id) {
                if(!((c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')))
                    throw std::invalid_argument("invalid BV identifier");
                expected_bvid+=char(c);
            }
        }
        else if(arg==L"--expect-route" || arg==L"--expect-map" || arg==L"--expect-official-revision") {
            auto &hash=arg==L"--expect-route"?expected_route:arg==L"--expect-map"?expected_map:expected_official_revision;
            auto digest=next();
            if(!hash.empty() || digest.size()!=64)
                throw std::invalid_argument("expected one route SHA-256 key");
            for(auto c:digest) {
                if(!((c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f')))
                    throw std::invalid_argument("invalid route key");
                hash+=char(c);
            }
        }
        else if(arg==L"--part") {
            if(command()) throw std::invalid_argument("do not combine --part with package commands");
            target();
        } else if(arg==L"--r11-reset-official") op(CatalogAction::reset_official);
        else if(arg==L"--r4-status") op(CatalogAction::status);
        else if(arg==L"--r4-list-part") {op(CatalogAction::list);target();}
        else if(arg==L"--r4-mark-part") {op(CatalogAction::complete);target();}
        else if(arg==L"--r5-reset-part") {op(CatalogAction::reset);target();}
        else if(arg==L"--r5-set-item") {
            op(CatalogAction::item);target();ordinal=positive();
            auto state=next();
            if(state.size()!=1 || state[0]<L'0' || state[0]>L'2')
                throw std::invalid_argument("state must be 0, 1 or 2");
            value=int(state[0]-L'0');
        }
        else return false;
        return true;
    }
};
void resolve_package(PackageRequest &,const std::filesystem::path &exe_dir,
                     const std::filesystem::path &local_dir,bool allow_auto_demo=true);
Series open_catalog(PackageRequest &,gt_map_info &,double scale=1,double rotation=0,int layer=-1);
std::string catalog_command(const PackageRequest &,const Series &,bool prefer_sqlite=true);
} // namespace tg
