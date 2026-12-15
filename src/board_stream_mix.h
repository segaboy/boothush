#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace boothush::board {

// Stream the common prefix of all clocked 44.1 kHz mono stems. An owner may
// be ahead by a few samples at a scheduler boundary. Leave its tail queued
// until the final flush, then use the same zero padding as the WAV mixer.
template<class Machine, class Sound>
bool stream_board_audio(Machine &m, Sound &out, std::string &error, bool final_flush = false) {
    struct Stem {
        std::vector<int16_t> *pcm;
        int32_t gain;
        bool extra;
    };
    if (m.audio_clocks.empty()) {
        error = "No audio source is bound to the board";
        return false;
    }
    std::vector<Stem> stems;
    stems.reserve(m.audio_clocks.size());
    std::size_t frames = final_flush ? 0 : SIZE_MAX;
    auto include_frames = [&](std::size_t count) {
        frames = final_flush ? std::max(frames, count) : std::min(frames, count);
    };
    std::size_t extras = 0;
    bool use_nes = false;
    int32_t nes_gain = 0;
    for (const auto &[id, clock] : m.audio_clocks) {
        if (!clock) {
            error = "Missing audio clock for " + id;
            return false;
        }
        const int32_t gain = m.trim(id);
        auto add = [&](auto &device, bool extra) {
            auto &pcm = device.stem_pcm;
            stems.push_back({&pcm, device.muted ? 0 : gain, extra});
            if (extra) ++extras;
            include_frames(pcm.size());
        };
        auto find_extra = [&](auto &pool) {
            auto it = pool.find(id);
            if (it == pool.end()) return false;
            add(it->second, true);
            return true;
        };
        if (id == "atari2600.tia_audio") add(m.tia, false);
        else if (id == "snes.dsp_sdsp") add(m.spc700.dsp, false);
        else if (id == "genesis.fm_ym2612") add(m.ym2612, false);
        else if (id == "genesis.psg_sn76489") add(m.psg, false);
        else if (id == "nes.apu_2a03" && m.nes_apu_active) {
            use_nes = true;
            nes_gain = m.nes_apu_muted ? 0 : gain;
            include_frames(m.nes_apu.samples().size());
        } else if (!(find_extra(m.extra_psgs) || find_extra(m.gb_apus) ||
                     find_extra(m.pokeys) || find_extra(m.pwms) || find_extra(m.ps1_spus) ||
                     find_extra(m.ay_psgs) || find_extra(m.wave_psgs) || find_extra(m.mikey_audios) ||
                     find_extra(m.o2_audios) || find_extra(m.dsp_audios) || find_extra(m.extra_tias) ||
                     find_extra(m.vrc6_audios) || find_extra(m.opll_audios) || find_extra(m.dpc_audios))) {
            error = "Missing audio source for " + id;
            return false;
        }
    }
    if (!frames) return true;

    // Match the board WAV mixer's integer division order, including the NES
    // pre-trim halving and headroom based on routing even for muted stems.
    const int32_t extra_divisor = extras > 8 ? 3 : 1;
    const int32_t master_divisor = extras >= 5 ? 2 : 1;
    std::array<int16_t, 4096> block;
    std::size_t sent = 0;
    while (sent < frames) {
        const auto count = std::min(block.size(), frames - sent);
        for (std::size_t i = 0; i < count; ++i) {
            const auto index = sent + i;
            int64_t mix = 0;
            for (const auto &stem : stems) {
                if (final_flush && index >= stem.pcm->size()) continue;
                const int32_t divisor = stem.extra ? extra_divisor : 1;
                mix += static_cast<int64_t>((*stem.pcm)[index]) * stem.gain / (256 * divisor);
            }
            if (use_nes && (!final_flush || index < m.nes_apu.samples().size()))
                mix += static_cast<int64_t>(m.nes_apu.samples()[index] / 2) * nes_gain / 256;
            mix = mix * m.master_gain_q8 / (256 * master_divisor);
            block[i] = static_cast<int16_t>(std::clamp<int64_t>(mix, -32768, 32767));
        }
        if (!out.push(block.data(), count)) {
            error = "Board audio output rejected a block";
            break;
        }
        sent += count;
    }

    // Retire only accepted blocks, even on failure. No oscillator, resampling
    // accumulator, or device clock is reset when dropping consumed samples.
    if (sent) {
        for (auto &stem : stems) {
            auto &pcm = *stem.pcm;
            pcm.erase(pcm.begin(), pcm.begin() + static_cast<std::ptrdiff_t>(std::min(sent, pcm.size())));
        }
        if (use_nes) m.nes_apu.consume_samples(std::min(sent, m.nes_apu.samples().size()));
    }
    return sent == frames;
}

} // namespace boothush::board
