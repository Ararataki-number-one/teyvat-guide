#pragma once
#include <cstdint>

namespace tg {
// A delayed global result may initialize a bounded local verification but may
// neither render an old pose nor skip the next-source evidence. Same
// generation, forward time, no scene cut and no intervening newer proof
// are independently required for either use.
struct SeedGate {
    std::uint64_t epoch{},current{};
    double sampled{},latest{},now{},newer_proof{-1.};
    bool scene_matches{};
    constexpr bool candidate() const noexcept {
        return epoch==current && scene_matches && sampled>newer_proof &&
               latest>=sampled && now>=latest && now-sampled<4.45;
    }
    constexpr bool display() const noexcept {
        return candidate() && now-sampled<=.44;
    }
};
constexpr bool should_wake_capture(bool stop,std::uint64_t epoch,std::uint64_t seen,
                                  std::uint64_t sequence,std::uint64_t observed) noexcept {
    return stop || epoch!=seen || sequence!=observed;
}
}
