#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace tg::sound {
enum class Cue { mark, clear, undo };
inline constexpr unsigned rate=22050;
// All three buffers are generated once, without a file or audio device.
// Discrete notes have individual envelopes (8ms attack, soft decay and
// release to zero), so note boundaries and the clip edges cannot click.
inline std::vector<unsigned char> make_wave(Cue cue) {
    const bool undo=cue==Cue::undo,clear=cue==Cue::clear;
    const unsigned ms=clear?260:undo?95:135, samples=(rate*ms+500)/1000;
    const std::array<double,3> hz=undo?std::array{1318.5,1046.5,0.}:std::array{1046.5,1318.5,1568.};
    const auto notes=clear?3u:2u;
    std::vector<unsigned char> out;out.reserve(44+samples*2);
    auto text=[&](const char *s) {for(unsigned i=0;i<4;++i) out.push_back(static_cast<unsigned char>(s[i]));};
    auto u16=[&](unsigned u){out.push_back(static_cast<unsigned char>(u));out.push_back(static_cast<unsigned char>(u>>8));};
    auto u32=[&](unsigned u){u16(u);u16(u>>16);};
    text("RIFF");u32(36+samples*2);text("WAVE");text("fmt ");u32(16);
    u16(1);u16(1);u32(rate);u32(rate*2);u16(2);u16(16);text("data");u32(samples*2);
    for(unsigned note=0;note<notes;++note) {
        const auto count=(note+1)*samples/notes-note*samples/notes;
        for(unsigned i=0;i<count;++i) {
            const double t=double(i)/rate, tail=double(count-1-i)/rate;
            const double envelope=std::min({1.,t/.008,tail/.008})*std::exp(-17.*std::max(0.,t-.008));
            const int pcm=int((undo?.13:.18)*32767.*envelope*std::sin(2*std::numbers::pi*hz[note]*t));
            u16(static_cast<std::uint16_t>(pcm));
        }
    }
    return out;
}
inline const std::vector<unsigned char> &wave(Cue c) {
    static const std::array<std::vector<unsigned char>,3> clips{make_wave(Cue::mark),make_wave(Cue::clear),make_wave(Cue::undo)};
    return clips[static_cast<unsigned>(c)];
}
} // namespace tg::sound
