#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

#ifdef _WIN32
#pragma push_macro("WIN32_LEAN_AND_MEAN")
#pragma push_macro("NOMINMAX")
#pragma push_macro("min")
#pragma push_macro("max")
#pragma push_macro("near")
#pragma push_macro("far")
#pragma push_macro("small")
#pragma push_macro("interface")
#pragma push_macro("ERROR")
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Some SDKs use the legacy far spelling here, even if a previous
// windows.h include has already restored the surrounding macro state.
#ifndef far
#define far FAR
#endif
#include <mmsystem.h>
#pragma pop_macro("ERROR")
#pragma pop_macro("interface")
#pragma pop_macro("small")
#pragma pop_macro("far")
#pragma pop_macro("near")
#pragma pop_macro("max")
#pragma pop_macro("min")
#pragma pop_macro("NOMINMAX")
#pragma pop_macro("WIN32_LEAN_AND_MEAN")
#endif

namespace boothush::board {

// Live monitor of the board's mix, mono or interleaved stereo. The guest and
// file capture never wait for the host playback clock. Queued counts
// submissions, not playback. A frame is one sample for every channel.
class BoardPlaySound {
public:
    uint64_t queued_frames = 0, dropped_frames = 0, failures = 0, queue_full = 0;

    BoardPlaySound() = default;
    BoardPlaySound(const BoardPlaySound &) = delete;
    BoardPlaySound &operator=(const BoardPlaySound &) = delete;

#ifdef _WIN32
    ~BoardPlaySound() { close(); }

    bool open(std::string &error, unsigned channels)
    {
        if (device_) return true;
        channels_ = channels;
        const auto bytes = static_cast<WORD>(2 * channels);
        const WAVEFORMATEX format{WAVE_FORMAT_PCM, static_cast<WORD>(channels), 44100, 44100u * bytes, bytes, 16, 0};
        HWAVEOUT device = nullptr;
        MMRESULT status = waveOutOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
        if (status != MMSYSERR_NOERROR) {
            ++failures;
            error = "Could not open board audio, waveOutOpen error " + std::to_string(status);
            return false;
        }
        device_ = device;
        for (auto &slot : slots_) {
            slot = std::make_unique<Block>();
            auto &header = slot->header;
            header.lpData = reinterpret_cast<LPSTR>(slot->samples);
            header.dwBufferLength = sizeof(slot->samples);
            status = waveOutPrepareHeader(device_, &header, sizeof(header));
            if (status != MMSYSERR_NOERROR) {
                ++failures;
                error = "Could not prepare board audio, waveOutPrepareHeader error " + std::to_string(status);
                slot.reset();
                close();
                return false;
            }
        }
        return true;
    }

    bool push(const int16_t *pcm, size_t count)
    {
        const size_t frames = count / channels_;
        if (!frames) return true;
        if (!device_ || !pcm || frames > block_frames) return drop(frames);
        for (auto &slot : slots_) {
            auto &header = slot->header;
            if (header.dwFlags & WHDR_INQUEUE) continue;
            header.dwBufferLength = static_cast<DWORD>(count * sizeof(int16_t));
            std::memcpy(slot->samples, pcm, header.dwBufferLength);
            if (waveOutWrite(device_, &header, sizeof(header)) != MMSYSERR_NOERROR) return drop(frames);
            queued_frames += frames;
            return true;
        }
        ++queue_full;
        return drop(frames);
    }

private:
    static constexpr size_t block_frames = 4096;
    struct Block {
        WAVEHDR header{};
        int16_t samples[2 * block_frames]{};
    };
    HWAVEOUT device_ = nullptr;
    size_t channels_ = 1;
    std::array<std::unique_ptr<Block>, 8> slots_;

    void close()
    {
        if (!device_) return;
        // Stop on exit, including any unplayed tail. Never free a buffer
        // still owned by a malfunctioning driver after a failed reset.
        if (waveOutReset(device_) != MMSYSERR_NOERROR) ++failures;
        for (auto &slot : slots_) {
            if (!slot) continue;
            if (waveOutUnprepareHeader(device_, &slot->header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                ++failures;
                slot.release();
            } else {
                slot.reset();
            }
        }
        if (waveOutClose(device_) != MMSYSERR_NOERROR) ++failures;
        device_ = nullptr;
    }
#else
    bool open(std::string &error, unsigned)
    {
        ++failures;
        error = "Live board audio requires Windows";
        return false;
    }

    bool push(const int16_t *, size_t frames) { return !frames || drop(frames); }
#endif

private:
    bool drop(size_t frames)
    {
        ++failures;
        dropped_frames += frames;
        return false;
    }
};

} // namespace boothush::board
