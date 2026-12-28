#pragma once

#include "board_snes_compare.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <poll.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace boothush::board {

// A fixed-size pipe packet contains one reference display sample and its
// associated 735 stereo pairs. Neither guest can outrun the other by more
// than the pipe capacity plus a small queue of published port frames.
class SnesLiveStream {
    using Clock = std::chrono::steady_clock;
    struct Frame {
        uint32_t index, width, height;
        std::vector<uint8_t> rgb;
    };
    SnesComparator &comp;
    const Clock::time_point deadline;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Frame> frames;
    bool closed = false;
    std::atomic<bool> cancelled{false};
    std::string failure;
#ifdef _WIN32
    // An ordinary Sleep(1) can round up to 15.6 ms per packet, pacing
    // both guests at nearly real time. Use a private high-resolution timer
    // without changing the system timer period. Older Windows versions
    // reject the flag and fall back to yielding to the producer.
    struct PipeWait {
        static constexpr DWORD high_resolution = 0x00000002;
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, high_resolution,
                                             TIMER_MODIFY_STATE | SYNCHRONIZE);
        ~PipeWait() { if (timer) CloseHandle(timer); }
        void pause() const {
            LARGE_INTEGER due{};
            due.QuadPart = -2000;  // Relative 200 microseconds, in 100 ns units.
            if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(timer, 10);
            } else {
                std::this_thread::yield();
            }
        }
    } pipe_wait;
#endif
    std::thread worker;

    // Read binary stdin without CRT text conversion. A short pipe read is
    // normal. The timeout also covers a hung producer or a missing EOF.
    void receive(uint8_t *p, size_t size, bool expect_eof = false) {
#ifdef _WIN32
        unsigned empty_polls = 0;
#endif
        while (size) {
            if (cancelled.load()) throw std::runtime_error("cancelled live comparison");
            if (Clock::now() >= deadline) throw std::runtime_error("live source timed out");
#ifdef _WIN32
            const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
            const DWORD type = GetFileType(input);
            DWORD count = 0;
            if (type == FILE_TYPE_PIPE) {
                DWORD available = 0;
                if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) {
                    if (GetLastError() == ERROR_BROKEN_PIPE && expect_eof) return;
                    throw std::runtime_error("truncated live source pipe");
                }
                if (!available) {
                    if (++empty_polls < 64) std::this_thread::yield();
                    else pipe_wait.pause();
                    continue;
                }
                empty_polls = 0;
            } else if (type != FILE_TYPE_DISK) {
                throw std::runtime_error("live comparison requires a binary pipe or file");
            }
            if (!ReadFile(input, p, static_cast<DWORD>(size), &count, nullptr)) {
                if (GetLastError() == ERROR_BROKEN_PIPE && expect_eof) return;
                throw std::runtime_error("live source read failed");
            }
#else
            pollfd fd{STDIN_FILENO, POLLIN, 0};
            const auto status = ::poll(&fd, 1, 20);
            if (!status || (status < 0 && errno == EINTR)) continue;
            if (status < 0) throw std::runtime_error("live source poll failed");
            const auto count = ::read(fd.fd, p, size);
            if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (count < 0) throw std::runtime_error("live source read failed");
#endif
            if (!count && expect_eof) return;
            if (!count) throw std::runtime_error("truncated live source frame");
            if (expect_eof) throw std::runtime_error("unexpected bytes after the last live source frame");
            p += count;
            size -= count;
        }
    }

    void consume() {
        std::vector<uint8_t> packet(SnesDumpLayout::kFrameBytes + SnesDumpLayout::kAudioFrameBytes);
        for (uint32_t n = 0; n < comp.live_frames; n += comp.stride) {
            Frame frame;
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [&]{ return !frames.empty() || closed; });
                if (frames.empty()) throw std::runtime_error("missing port sample at frame " + std::to_string(n));
                frame = std::move(frames.front());
                frames.pop_front();
                ready.notify_all();
            }
            if (frame.index != n) throw std::runtime_error("out of order live port sample");
            try {
                receive(packet.data(), packet.size());
            } catch (const std::exception &e) {
                throw std::runtime_error(std::string(e.what()) + " at frame " + std::to_string(n));
            }
            if (comp.compare_audio) {
                const auto *pcm = packet.data() + SnesDumpLayout::kFrameBytes;
                double sum = 0;
                for (size_t i = 0; i < SnesDumpLayout::kAudioFrameBytes; i += 4) {
                    const int32_t li = static_cast<int32_t>(detail::read_s16le(pcm + i));
                    const int32_t ri = static_cast<int32_t>(detail::read_s16le(pcm + i + 2));
                    const int32_t mag = std::max(std::abs(li), std::abs(ri));
                    if (mag > comp.source_audio_peak) comp.source_audio_peak = mag;
                    if (mag >= 32767) ++comp.source_audio_clipped;
                    const double mono = 0.5 * (static_cast<double>(li) + static_cast<double>(ri));
                    sum += mono * mono;
                }
                comp.source_envelopes.push_back(std::sqrt(sum / SnesDumpLayout::kAudioSamplesPerFrame));
            }
            std::string err;
            if (!comp.observe_frame(n, frame.rgb.data(), frame.width, frame.height, err, packet.data()))
                throw std::runtime_error(err);
        }
        receive(packet.data(), 1, true);
    }

public:
    SnesLiveStream(SnesComparator &c, uint32_t timeout_ms)
        : comp(c), deadline(Clock::now() + std::chrono::milliseconds(timeout_ms)), worker([this] {
            try { consume(); }
            catch (const std::exception &e) {
                std::lock_guard lock(mutex);
                failure = e.what();
                ready.notify_all();
            }
        }) {}

    void submit(uint32_t idx, uint32_t w, uint32_t h, std::vector<uint8_t> &&rgb) {
        std::unique_lock lock(mutex);
        if (!ready.wait_until(lock, deadline, [&]{ return frames.size() < 8 || !failure.empty(); }))
            throw std::runtime_error("live comparison timeout");
        if (!failure.empty()) throw std::runtime_error(failure);
        frames.push_back({idx, w, h, std::move(rgb)});
        ready.notify_all();
    }
    void finish() {
        {
            std::lock_guard lock(mutex);
            closed = true;
            ready.notify_all();
        }
        worker.join();
        if (!failure.empty()) throw std::runtime_error(failure);
    }
    ~SnesLiveStream() {
        if (worker.joinable()) {
            cancelled.store(true);
            {
                std::lock_guard lock(mutex);
                closed = true;
                ready.notify_all();
            }
            worker.join();
        }
    }
};
} // namespace boothush::board
