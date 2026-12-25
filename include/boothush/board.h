#ifndef BOOTHUSH_PUBLIC_BOARD_H
#define BOOTHUSH_PUBLIC_BOARD_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(BOOTHUSH_BOARD_BUILD)
# define BH_BOARD_API __declspec(dllexport)
#elif defined(_WIN32) && defined(BOOTHUSH_BOARD_SHARED)
# define BH_BOARD_API __declspec(dllimport)
#else
# define BH_BOARD_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define BH_BOARD_API_VERSION 1u
#define BH_BOARD_MAX_STEP_US 1000000u
#define BH_BOARD_MAX_TICKS 1000000000u
#define BH_BOARD_MAX_TIMEOUT_MS 60000u
#define BH_BOARD_AUDIO_RATE 44100u
/* Sample periods that a board keeps for its host. A stereo board has two
   16-bit samples in each of them. */
#define BH_BOARD_AUDIO_CAPACITY (BH_BOARD_AUDIO_RATE * 2u)

typedef struct bh_board bh_board;
typedef enum bh_board_result {
    BH_BOARD_OK = 0,
    BH_BOARD_INVALID_ARGUMENT = 1,
    BH_BOARD_INVALID_MACHINE = 2,
    BH_BOARD_INVALID_IMAGES = 3,
    BH_BOARD_UNSUPPORTED = 4,
    BH_BOARD_OUT_OF_RANGE = 5,
    BH_BOARD_NO_FRAME = 6,
    BH_BOARD_BUFFER_TOO_SMALL = 7,
    BH_BOARD_DRAIN_AUDIO = 8,
    BH_BOARD_TICK_LIMIT = 9,
    BH_BOARD_TIMEOUT = 10,
    BH_BOARD_GUEST_FAULT = 11,
    BH_BOARD_AUDIO_FAULT = 12,
    BH_BOARD_INTERNAL_ERROR = 13
} bh_board_result;

enum bh_board_buttons {
    BH_BOARD_FORWARD = 1, BH_BOARD_BACK = 2,
    BH_BOARD_LEFT = 4, BH_BOARD_RIGHT = 8,
    BH_BOARD_TURN_LEFT = 16, BH_BOARD_TURN_RIGHT = 32,
    BH_BOARD_USE = 64, BH_BOARD_FIRE = 128,
    BH_BOARD_RESTART = 256, BH_BOARD_JUMP = 512,
    /* From board v22 on. button_mask says which ones a board has. */
    BH_BOARD_HAND_BRAKE = 1024, BH_BOARD_LOOK_BACK = 2048,
    BH_BOARD_CAMERA = 4096, BH_BOARD_DISPLAY = 8192
};

typedef struct bh_board_state {
    uint32_t size; /* Set to sizeof(bh_board_state) before calling. */
    uint32_t button_mask, buttons;
    uint32_t width, height; /* RGB24 publication size, or zero. */
    uint32_t audio_rate, audio_pending; /* 16-bit samples of all channels. */
    uint32_t terminal_result; /* Zero while runnable. */
    uint64_t deadline_us, boundary_ns; /* Last successful stop. */
    uint64_t ticks, controls_reads, publications, last_publication_ns;
    uint64_t trace_dropped;
    char lock_sha256[65];
    uint32_t audio_channels; /* 1, 2 for interleaved stereo, zero without sound. */
} bh_board_state;

BH_BOARD_API uint32_t bh_board_api_version(void);
/* Resolve a .bhm or validate a lock, then load its bound guest images.
   error may be NULL with capacity zero. On failure *out is NULL. */
BH_BOARD_API bh_board_result bh_board_open(const char *machine_path, const char *images_path,
                                          bh_board **out, char *error, size_t capacity);
BH_BOARD_API void bh_board_close(bh_board *board);
BH_BOARD_API bh_board_result bh_board_get_state(const bh_board *board, bh_board_state *state);
BH_BOARD_API const char *bh_board_last_error(const bh_board *board);
BH_BOARD_API bh_board_result bh_board_set_buttons(bh_board *board, uint32_t buttons);
/* Execute dispatches strictly before this absolute guest time. */
BH_BOARD_API bh_board_result bh_board_run_until(bh_board *board, uint64_t deadline_us,
                                               uint64_t max_ticks, uint32_t timeout_ms);
/* Read physical bytes without bus activity or device side effects. */
BH_BOARD_API bh_board_result bh_board_read_bank(const bh_board *board, const char *bank_id,
                                               uint64_t offset, uint8_t *bytes, size_t length);
/* Query either size with NULL, 0. Short buffers never consume data.
   RGB is the latest publication. A successful PCM copy drains pending samples.
   Capacity and samples count 16-bit values, so a stereo pair counts as two. */
BH_BOARD_API bh_board_result bh_board_read_rgb24(const bh_board *board, uint8_t *rgb,
                                                size_t capacity, size_t *bytes);
BH_BOARD_API bh_board_result bh_board_read_pcm(bh_board *board, int16_t *pcm,
                                              size_t capacity, size_t *samples);

/* Optional analog controls (additive v1 extension), for boards whose ARM60 has
 * a window for them. The word holds a stick in two signed bytes, x to the right
 * and y up, then a left and a right trigger from 0 to 255. It is zero at rest,
 * so that a guest can fall back to the buttons. The word stays set. */
#define BH_BOARD_AXES(x, y, left, right) \
    ((uint32_t)(uint8_t)(x) | (uint32_t)(uint8_t)(y) << 8 | \
     (uint32_t)(uint8_t)(left) << 16 | (uint32_t)(uint8_t)(right) << 24)
BH_BOARD_API bh_board_result bh_board_set_axes(bh_board *board, uint32_t axes);

/* The motors of a gamepad (additive v1 extension), for boards whose ARM60 has
 * a window for them: the heavy one in the low byte and the light one above it,
 * each from 0 to 255. They rest a quarter of a second of guest time after the
 * guest has written the word for the last time. */
BH_BOARD_API bh_board_result bh_board_get_motors(const bh_board *board, uint32_t *motors);

/* Optional persistent memory (additive v1 extension). The image manifest's
 * "save" entry chooses the RAM. Mount a UTF-8 path once, before the first run.
 * A missing file starts empty. Commit writes atomically and refuses to replace
 * a file that changed since the last commit. Closing the board never commits. */
BH_BOARD_API bh_board_result bh_board_mount_save(bh_board *board, const char *path);
BH_BOARD_API bh_board_result bh_board_commit_save(bh_board *board);

/* Optional fast-execution controls and direct physical memory writes (additive v1 extension). */
enum {
    BH_BOARD_RUN_WARP_IDLE = 1u << 0,
    BH_BOARD_RUN_SKIP_AUDIO = 1u << 1,
    BH_BOARD_RUN_SKIP_VIDEO = 1u << 2,
    BH_BOARD_RUN_SKIP_MEDIA = BH_BOARD_RUN_SKIP_AUDIO | BH_BOARD_RUN_SKIP_VIDEO
};
BH_BOARD_API bh_board_result bh_board_set_run_flags(bh_board *board, uint32_t flags);
BH_BOARD_API bh_board_result bh_board_set_idle_range(bh_board *board, const char *cpu_id,
                                                     uint64_t idle_begin, uint64_t idle_end);
BH_BOARD_API bh_board_result bh_board_write_bank(bh_board *board, const char *bank_id,
                                                 uint64_t offset, const void *bytes, size_t length);

#ifdef __cplusplus
}
#endif
#endif
