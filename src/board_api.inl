// Included once from custom_board.cpp so the C interface uses the CLI's
// scheduler, bus, guest reset and mixer without exposing C++ internals.
#include "boothush/board.h"
#include <memory>

struct bh_board {};

// Fields added at the end must fit the padding that callers of version 1
// already allocate, because the size is part of the call.
static_assert(sizeof(bh_board_state) == 160);

namespace {
struct BoardSession final : bh_board {
    boothush::board::CustomBoardMachine machine;
    uint64_t deadline_us = 0, boundary_ns = 0;
    bh_board_result terminal = BH_BOARD_OK;
    char error[512]{};
    std::vector<int16_t> pending;

    bool push(const int16_t *data, size_t count) {
        if (count > size_t{BH_BOARD_AUDIO_CAPACITY} * machine.audio_channels() - pending.size()) return false;
        pending.insert(pending.end(), data, data + count);
        return true;
    }

    bh_board_result stop(bh_board_result status, const char *message) {
        const auto &fault = machine.fault;
        if (fault.active) {
            std::snprintf(error, sizeof(error), "%s: %s (%s pc=%08x address=%08x)",
                          fault.code.c_str(), fault.reason.c_str(), fault.master_id.c_str(),
                          unsigned(fault.pc), unsigned(fault.address));
        } else {
            std::snprintf(error, sizeof(error), "%s", message);
        }
        terminal = status;
        return status;
    }
};
} // namespace

extern "C" {

uint32_t bh_board_api_version(void) { return BH_BOARD_API_VERSION; }

bh_board_result bh_board_open(const char *machine_path, const char *images_path,
                              bh_board **out, char *error, size_t capacity) {
    if (out) *out = nullptr;
    if (capacity && !error) return BH_BOARD_INVALID_ARGUMENT;
    if (capacity) error[0] = '\0';
    auto fail = [&](bh_board_result status, const char *message) {
        if (capacity) std::snprintf(error, capacity, "%s", message);
        return status;
    };
    if (!out || !machine_path || !*machine_path || !images_path || !*images_path)
        return fail(BH_BOARD_INVALID_ARGUMENT, "Expected machine path, image manifest path and output handle");
    try {
        auto resolved = boothush::board::resolve_machine_file(machine_path);
        if (!resolved.ok) return fail(BH_BOARD_INVALID_MACHINE, resolved.error_message.c_str());
        auto session = std::make_unique<BoardSession>();
        auto &machine = session->machine;
        std::string detail;
        if (!machine.init_from_lock(resolved.lock_doc, detail))
            return fail(BH_BOARD_INVALID_MACHINE, detail.c_str());
        if (!machine.load_images(images_path, detail))
            return fail(BH_BOARD_INVALID_IMAGES, detail.c_str());
        machine.connect_player();
        if (machine.play_bus && !machine.player_active()) machine.play_bus = false;
        *out = session.release();
        return BH_BOARD_OK;
    } catch (const boothush::board::BoardAccessFaultException &) {
        return fail(BH_BOARD_INVALID_IMAGES, "Bus fault during processor reset");
    } catch (const std::exception &e) {
        return fail(BH_BOARD_INTERNAL_ERROR, e.what());
    } catch (...) {
        return fail(BH_BOARD_INTERNAL_ERROR, "Board initialization failed");
    }
}

void bh_board_close(bh_board *board) { delete static_cast<BoardSession *>(board); }

const char *bh_board_last_error(const bh_board *board) {
    return board ? static_cast<const BoardSession *>(board)->error : "Invalid board handle";
}

bh_board_result bh_board_get_state(const bh_board *board, bh_board_state *state) {
    if (!board || !state || state->size != sizeof(*state)) return BH_BOARD_INVALID_ARGUMENT;
    const auto &session = *static_cast<const BoardSession *>(board);
    const auto &m = session.machine;
    *state = {};
    state->size = sizeof(*state);
    if (m.play_bus) {
        state->button_mask = m.play_mask;
        state->buttons = m.play_keys;
        state->width = m.screen_width();
        state->height = m.screen_height();
    }
    if (!m.audio_clocks.empty()) {
        state->audio_rate = BH_BOARD_AUDIO_RATE;
        state->audio_channels = m.audio_channels();
    }
    state->audio_pending = static_cast<uint32_t>(session.pending.size());
    state->terminal_result = session.terminal;
    state->deadline_us = session.deadline_us;
    state->boundary_ns = session.boundary_ns;
    state->ticks = m.steps_completed;
    state->controls_reads = m.key_reads;
    state->publications = m.play_frames;
    state->last_publication_ns = m.last_publish_ns;
    state->trace_dropped = m.trace_dropped;
    std::snprintf(state->lock_sha256, sizeof(state->lock_sha256), "%s", m.lock_sha256.c_str());
    return BH_BOARD_OK;
}

bh_board_result bh_board_set_buttons(bh_board *board, uint32_t buttons) {
    if (!board) return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    if (session.terminal) return session.terminal;
    auto &m = session.machine;
    if (!m.play_bus) return BH_BOARD_UNSUPPORTED;
    if (buttons & ~m.play_mask) return BH_BOARD_OUT_OF_RANGE;
    m.play_keys = buttons;
    return BH_BOARD_OK;
}

bh_board_result bh_board_set_axes(bh_board *board, uint32_t axes) {
    if (!board) return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    if (session.terminal) return session.terminal;
    auto &m = session.machine;
    if (!m.play_bus || !m.axes_port) return BH_BOARD_UNSUPPORTED;
    m.play_axes = axes;
    return BH_BOARD_OK;
}

bh_board_result bh_board_get_motors(const bh_board *board, uint32_t *motors) {
    if (!board || !motors) return BH_BOARD_INVALID_ARGUMENT;
    const auto &session = *static_cast<const BoardSession *>(board);
    if (!session.machine.motors_port) return BH_BOARD_UNSUPPORTED;
    *motors = session.terminal ? 0 : session.machine.motors(session.boundary_ns);
    return BH_BOARD_OK;
}

bh_board_result bh_board_run_until(bh_board *board, uint64_t deadline_us,
                                   uint64_t max_ticks, uint32_t timeout_ms) {
    if (!board) return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    if (session.terminal) return session.terminal;
    if (deadline_us <= session.deadline_us || deadline_us > UINT64_MAX / 1000 ||
        deadline_us - session.deadline_us > BH_BOARD_MAX_STEP_US ||
        !max_ticks || max_ticks > BH_BOARD_MAX_TICKS ||
        !timeout_ms || timeout_ms > BH_BOARD_MAX_TIMEOUT_MS) return BH_BOARD_INVALID_ARGUMENT;
    // Leave one maximum step of headroom for a host that has not polled sound.
    auto &m = session.machine;
    if (!m.skip_audio && session.pending.size() >= size_t{BH_BOARD_AUDIO_RATE} * m.audio_channels())
        return BH_BOARD_DRAIN_AUDIO;
    try {
        // A stepping host can request the deferred picture via bh_board_read_rgb24.
        const std::string stop = m.run_loop(max_ticks, timeout_ms, deadline_us);
        if (stop != "guest_time_limit") {
            if (stop == "timeout") return session.stop(BH_BOARD_TIMEOUT, "Wall time expired");
            if (stop == "tick_limit") return session.stop(BH_BOARD_TICK_LIMIT, "Tick budget exhausted");
            return session.stop(BH_BOARD_GUEST_FAULT, stop.c_str());
        }
        std::string detail;
        if (!m.skip_audio && !m.audio_clocks.empty() && !boothush::board::stream_board_audio(m, session, detail))
            return session.stop(BH_BOARD_AUDIO_FAULT, detail.c_str());
        session.deadline_us = deadline_us;
        session.boundary_ns = m.boundary_ns;
        return BH_BOARD_OK;
    } catch (const boothush::board::BoardAccessFaultException &) {
        return session.stop(BH_BOARD_GUEST_FAULT, "Bus fault");
    } catch (const std::exception &e) {
        return session.stop(BH_BOARD_INTERNAL_ERROR, e.what());
    } catch (...) {
        return session.stop(BH_BOARD_INTERNAL_ERROR, "Board execution failed");
    }
}

bh_board_result bh_board_mount_save(bh_board *board, const char *path) {
    if (!board || !path || !*path) return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    if (session.terminal) return session.terminal;
    auto &m = session.machine;
    if (m.save_region.bank.empty()) return BH_BOARD_UNSUPPORTED;
    if (m.steps_completed || m.battery.mounted()) return BH_BOARD_INVALID_ARGUMENT;
    try {
        std::string detail;
        if (m.mount_save(boothush::board::board_path_utf8(path), detail)) return BH_BOARD_OK;
        std::snprintf(session.error, sizeof(session.error), "%s", detail.c_str());
        return BH_BOARD_INVALID_IMAGES;
    } catch (const std::exception &e) {
        std::snprintf(session.error, sizeof(session.error), "%s", e.what());
        return BH_BOARD_INTERNAL_ERROR;
    }
}

bh_board_result bh_board_commit_save(bh_board *board) {
    if (!board) return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    if (!session.machine.battery.mounted()) return BH_BOARD_UNSUPPORTED;
    try {
        std::string detail;
        if (session.machine.battery.save(detail)) return BH_BOARD_OK;
        std::snprintf(session.error, sizeof(session.error), "%s", detail.c_str());
    } catch (const std::exception &e) {
        std::snprintf(session.error, sizeof(session.error), "%s", e.what());
    }
    return BH_BOARD_INTERNAL_ERROR;
}

bh_board_result bh_board_read_bank(const bh_board *board, const char *bank_id,
                                   uint64_t offset, uint8_t *bytes, size_t length) {
    if (!board || !bank_id || !*bank_id || !bytes || !length) return BH_BOARD_INVALID_ARGUMENT;
    const auto &banks = static_cast<const BoardSession *>(board)->machine.banks;
    // Avoid an allocating string conversion or a bus transaction.
    for (const auto &[id, bank] : banks) {
        if (id != bank_id) continue;
        if (offset > bank.data.size() || length > bank.data.size() - offset)
            return BH_BOARD_OUT_OF_RANGE;
        std::memcpy(bytes, bank.data.data() + static_cast<size_t>(offset), length);
        return BH_BOARD_OK;
    }
    return BH_BOARD_UNSUPPORTED;
}

bh_board_result bh_board_read_rgb24(const bh_board *board, uint8_t *rgb,
                                    size_t capacity, size_t *bytes) {
    if (!board || !bytes || (!rgb && capacity)) return BH_BOARD_INVALID_ARGUMENT;
    auto &m = const_cast<BoardSession *>(static_cast<const BoardSession *>(board))->machine;
    *bytes = 0;
    if (!m.play_bus) return BH_BOARD_UNSUPPORTED;
    if (!m.play_frames) return BH_BOARD_NO_FRAME;
    if (m.deferred_publish && m.pce_mixed) {
        try { m.play_rgb = m.pce_video.compose(m.vdp); }
        catch (...) { return BH_BOARD_INTERNAL_ERROR; }
        m.deferred_publish = false;
    }
    if (m.play_rgb.size() != size_t(m.screen_width()) * m.screen_height() * 3)
        return BH_BOARD_INTERNAL_ERROR;
    *bytes = m.play_rgb.size();
    if (!rgb) return BH_BOARD_OK;
    if (capacity < *bytes) return BH_BOARD_BUFFER_TOO_SMALL;
    std::memcpy(rgb, m.play_rgb.data(), *bytes);
    return BH_BOARD_OK;
}

bh_board_result bh_board_read_pcm(bh_board *board, int16_t *pcm,
                                  size_t capacity, size_t *samples) {
    if (!board || !samples || (!pcm && capacity)) return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    *samples = session.pending.size();
    if (session.machine.audio_clocks.empty()) return BH_BOARD_UNSUPPORTED;
    if (!pcm || !*samples) return BH_BOARD_OK;
    if (capacity < *samples) return BH_BOARD_BUFFER_TOO_SMALL;
    std::memcpy(pcm, session.pending.data(), *samples * sizeof(*pcm));
    session.pending.clear();
    return BH_BOARD_OK;
}

bh_board_result bh_board_set_run_flags(bh_board *board, uint32_t flags) {
    if (!board) return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    if (session.terminal) return session.terminal;
    if (flags & ~uint32_t(BH_BOARD_RUN_WARP_IDLE | BH_BOARD_RUN_SKIP_AUDIO | BH_BOARD_RUN_SKIP_VIDEO))
        return BH_BOARD_INVALID_ARGUMENT;
    auto &m = session.machine;
    m.warp_idle = (flags & BH_BOARD_RUN_WARP_IDLE) != 0;
    m.skip_audio = (flags & BH_BOARD_RUN_SKIP_AUDIO) != 0;
    m.skip_video = (flags & BH_BOARD_RUN_SKIP_VIDEO) != 0;
    // run_loop binds the active processors' counters before the first step.
    return BH_BOARD_OK;
}

bh_board_result bh_board_set_idle_range(bh_board *board, const char *cpu_id,
                                        uint64_t idle_begin, uint64_t idle_end) {
    if (!board || !cpu_id || !*cpu_id || idle_begin >= idle_end || idle_end > (uint64_t{1} << 32))
        return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    if (session.terminal) return session.terminal;
    auto &m = session.machine;
    try {
        const std::string id(cpu_id);
        if (!m.is_cpu_active(id)) return BH_BOARD_UNSUPPORTED;
        m.idle_profiles[id] = {idle_begin, idle_end};
    } catch (...) {
        return BH_BOARD_INTERNAL_ERROR;
    }
    return BH_BOARD_OK;
}

bh_board_result bh_board_write_bank(bh_board *board, const char *bank_id,
                                    uint64_t offset, const void *bytes, size_t length) {
    if (!board || !bank_id || !*bank_id || !bytes || !length) return BH_BOARD_INVALID_ARGUMENT;
    auto &session = *static_cast<BoardSession *>(board);
    if (session.terminal) return session.terminal;
    auto &banks = session.machine.banks;
    for (auto &[id, bank] : banks) {
        if (id != bank_id) continue;
        if (offset > bank.data.size() || length > bank.data.size() - offset)
            return BH_BOARD_OUT_OF_RANGE;
        std::memcpy(bank.data.data() + static_cast<size_t>(offset), bytes, length);
        boothush::board::mark_bank_write(bank, offset, static_cast<uint32_t>(std::min<size_t>(length, UINT32_MAX)));
        return BH_BOARD_OK;
    }
    return BH_BOARD_UNSUPPORTED;
}

} // extern "C"
