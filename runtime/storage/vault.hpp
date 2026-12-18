#pragma once
#include "series.hpp"
#include "progress.hpp"
#include <unordered_set>

namespace tg {
// Bindings always follow verified Series::parts, never archive filenames.
using Bindings=std::vector<Progress*>;
struct MigrationReport {
    int exact{}, sequence{}, nearby{}, existing{}, conflicts{}, unmatched{}, versions{};
    int official{};
    int applied() const {return exact+sequence+nearby+official;}
    std::string json() const;
};
MigrationReport register_versions(const Series&,const Bindings&);
int export_vault(const Series&,const Bindings&,const std::filesystem::path&);
MigrationReport import_vault(const Series&,const Bindings&,const std::filesystem::path&,
                             const std::unordered_set<PinId> *verified_ids=nullptr);
}
