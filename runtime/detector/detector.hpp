#pragma once
#include "int8.hpp"
#include "../kinds.hpp"

namespace tg {
enum class AutoMarkMode { off, core, all };
constexpr bool core_kind(Kind k) {
    return k==Kind::chest || k==Kind::investigate || k==Kind::oculus;
}
constexpr bool enabled_for(AutoMarkMode mode,Kind k) {
    return mode!=AutoMarkMode::off && k!=Kind::unknown && k!=Kind::other &&
           (mode==AutoMarkMode::all || core_kind(k));
}
struct Target {
    int index{-1};
    Kind kind{Kind::unknown};
    double distance{1e9};
    double map_x{NAN},map_y{NAN}; // normalized 240x240 coordinates of expected star
    bool valid() const {return index>=0 && kind!=Kind::unknown && kind!=Kind::other &&
                               distance>=0 && distance<=25.;}
};
struct Signals {
    bool prompt{},star{},reward{};
    Kind classification{Kind::unknown};
    bool added_reward{};
};
struct LootLine {
    int top{},height{},icon{},text{};
    std::array<int,16> columns{};
    std::array<int,4> palette{};
    int contrast{};
    double seen{};
};
struct LootLines {
    std::array<LootLine,21> lines{};
    int count{};
};
// Read-only visual cues for calibration, never sufficient to mark a target.
// The same shape, palette and text-band checks are used by observe().
struct ChestLootEvidence {
    int rose_pixels{},violet_pixels{},text_bands{};
    bool pink() const {return rose_pixels>=26 && text_bands>0;}
    bool crowded() const {return text_bands>=3;}
};
bool white_chest_prompt(const Buffer<300,120>&);
ChestLootEvidence chest_loot_evidence(const Buffer<300,200>&);
class Detector {
    Model model_;
    int target_{-1};
    Kind expected_{Kind::unknown};
    double last_time_{-1}, disappear_{-1}, cooldown_{0};
    bool last_active_{},last_reward_{},baseline_{},star_source_{};
    int stable_{},slot_x_{},slot_y_{},slot_size_{};
    double armed_at_{-1};
    bool contaminated_{};
    Kind classified_{Kind::unknown};
    unsigned inferences_{},loot_inferences_{};
    std::uint64_t gate_{},epoch_{};
    LootLines history_{};
    int transition(Target t,double now,Signals s);
    bool stale(Target t,double now) const {
        return t.index!=target_ || t.kind!=expected_ || now<=last_time_ || now-last_time_>.40;
    }
public:
    explicit Detector(Model model=Model::builtin()):model_(model){}
    int update(Target target,double now,Signals s);
    int observe(Target target,const CaptureFrame &frame);
    unsigned inferences() const {return inferences_;}
    unsigned loot_inferences() const {return loot_inferences_;}
    void reset();
};
} // namespace tg

