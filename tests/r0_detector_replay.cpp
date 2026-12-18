// Test-only source to compile against the unmodified R0 detector.
// Binary stdin records: 240x240 map, 300x120 prompt, 300x200 loot (packed BGRA).
#include "detector/detector.hpp"
#include <array>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <string_view>

int main(int argc, char **argv) {
    if (argc != 6 || std::string_view(argv[2]) != "replay") {
        std::cerr << "Usage: r0-detector-replay - replay <chest|oculus|investigate> x y\n";
        return 2;
    }
    const auto category = tg::kind_of(argv[3]);
    if (category == tg::Kind::unknown) return 2;
    tg::Detector detector;
    tg::CaptureFrame f{};
    // The R0 API has no projected star position; it ignores the last two args.
    tg::Target target{1, category, 12.0};
    std::size_t index = 0;
    for (;;) {
        const auto size = f.map.bgra.size();
        const auto n = std::fread(f.map.bgra.data(), 1, size, stdin);
        if (n == 0 && std::feof(stdin)) break;
        if (n != size ||
            std::fread(f.prompt.bgra.data(), 1, f.prompt.bgra.size(), stdin) != f.prompt.bgra.size() ||
            std::fread(f.loot.bgra.data(), 1, f.loot.bgra.size(), stdin) != f.loot.bgra.size()) {
            std::cerr << "Incomplete BGRA replay record\n";
            return 2;
        }
        f.time = (index++ + 1) * .125;
        const auto marked = detector.observe(target, f) >= 0;
        std::cout << marked << ' ' << detector.inferences() << '\n';
    }
    return !std::cout.good();
}
