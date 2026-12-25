/* C host for the synthetic WAD, v10 GPU guest and matching machine. */
#include "boothush/board.h"
#include <stdio.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "line %d: %s\nA: %s\nB: %s\nopen: %s\n", \
            __LINE__, #test, bh_board_last_error(a), bh_board_last_error(b), error); \
    goto cleanup; \
} } while (0)
#define OK(call) CHECK((call) == BH_BOARD_OK)
#define ADVANCE(handle, us) OK(bh_board_run_until(handle, us, 100000000, 30000))

static uint8_t frame_a[320 * 240 * 3], frame_b[sizeof(frame_a)];
static int16_t pcm_a[BH_BOARD_AUDIO_CAPACITY], pcm_b[BH_BOARD_AUDIO_CAPACITY];

static int guest_word(const bh_board *board, uint32_t offset, uint32_t expected) {
    uint8_t x[4];
    return bh_board_read_bank(board, "3do.dram_2m", offset, x, sizeof(x)) == BH_BOARD_OK &&
           (x[0] | (uint32_t)x[1] << 8 | (uint32_t)x[2] << 16 | (uint32_t)x[3] << 24) == expected;
}

/* Q8 position and last_keys come from the v10 fixture's PlayState. */
static int player(const bh_board *board, uint32_t x, uint32_t keys) {
    return guest_word(board, 0x10000, x) && guest_word(board, 0x1004c, keys);
}

static int nonzero(const void *buffer, size_t count) {
    const unsigned char *bytes = buffer;
    size_t i;
    for (i = 0; i < count; ++i) if (bytes[i]) return 1;
    return 0;
}

int main(int argc, char **argv) {
    bh_board *a = NULL, *b = NULL;
    bh_board_state sa = {0}, sb = {0};
    char error[512] = {0};
    size_t bytes, first, second, total;
    uint32_t motors = 7;
    int result = 1;

    CHECK(argc == 3);
    CHECK(bh_board_api_version() == 1 && BH_BOARD_API_VERSION == 1);
    CHECK(bh_board_open(NULL, argv[2], &a, error, sizeof(error)) == BH_BOARD_INVALID_ARGUMENT);
    CHECK(!a && *error);
    CHECK(bh_board_open(argv[2], argv[2], &a, error, sizeof(error)) == BH_BOARD_INVALID_MACHINE);
    CHECK(!a && *error);
    CHECK(bh_board_open(argv[1], argv[1], &a, error, sizeof(error)) == BH_BOARD_INVALID_IMAGES);
    CHECK(!a && *error);
    OK(bh_board_open(argv[1], argv[2], &a, error, sizeof(error)));
    OK(bh_board_open(argv[1], argv[2], &b, error, sizeof(error)));
    CHECK(a && b && a != b);
    CHECK(bh_board_get_state(a, &sa) == BH_BOARD_INVALID_ARGUMENT);
    sa.size = sizeof(sa);
    sb.size = sizeof(sb);
    OK(bh_board_get_state(a, &sa));
    CHECK(!strcmp(sa.lock_sha256, "19e550bd61975f976b59750e822ac9e2ff08c5bf6cbe1c2a3c5fb5935698c129"));
    CHECK(!sa.ticks && !sa.publications);
    CHECK(sa.button_mask == 1023 && sa.audio_rate == 44100 && sa.audio_channels == 1);
    CHECK(sa.width == 320 && sa.height == 240);
    CHECK(bh_board_read_rgb24(a, NULL, 0, &bytes) == BH_BOARD_NO_FRAME && !bytes);
    CHECK(bh_board_set_buttons(a, 1024) == BH_BOARD_OUT_OF_RANGE);
    CHECK(bh_board_set_axes(a, BH_BOARD_AXES(-1, 0, 0, 255)) == BH_BOARD_UNSUPPORTED);
    CHECK(bh_board_get_motors(a, &motors) == BH_BOARD_UNSUPPORTED && motors == 7);
    CHECK(bh_board_read_bank(a, "missing", 0, frame_a, 1) == BH_BOARD_UNSUPPORTED);
    CHECK(bh_board_read_bank(a, "3do.dram_2m", UINT64_MAX, frame_a, 4) == BH_BOARD_OUT_OF_RANGE);
    CHECK(bh_board_read_bank(a, "3do.dram_2m", 0, frame_a, SIZE_MAX) == BH_BOARD_OUT_OF_RANGE);
    CHECK(bh_board_write_bank(a, "missing", 0, frame_a, 1) == BH_BOARD_UNSUPPORTED);
    CHECK(bh_board_write_bank(a, "3do.dram_2m", 0, NULL, 1) == BH_BOARD_INVALID_ARGUMENT);
    CHECK(bh_board_write_bank(a, "3do.dram_2m", UINT64_MAX, frame_a, 1) == BH_BOARD_OUT_OF_RANGE);
    CHECK(bh_board_write_bank(a, "3do.dram_2m", 0x1fffff, frame_a, 2) == BH_BOARD_OUT_OF_RANGE);
    CHECK(bh_board_set_run_flags(a, UINT32_MAX) == BH_BOARD_INVALID_ARGUMENT);
    CHECK(bh_board_set_idle_range(a, "missing", 0, 4) == BH_BOARD_UNSUPPORTED);
    CHECK(bh_board_set_idle_range(a, "3do.cpu_arm60", 4, 4) == BH_BOARD_INVALID_ARGUMENT);
    CHECK(bh_board_set_idle_range(a, "3do.cpu_arm60", 0, UINT64_MAX) == BH_BOARD_INVALID_ARGUMENT);
    CHECK(bh_board_run_until(a, UINT64_MAX, 1, 1) == BH_BOARD_INVALID_ARGUMENT);
    CHECK(bh_board_run_until(a, 5, 0, 1) == BH_BOARD_INVALID_ARGUMENT);

    /* No input poll until 216667 us. Split just before the first poll. */
    ADVANCE(a, 200000);
    CHECK(player(a, 640, 0));
    OK(bh_board_read_pcm(a, pcm_a, BH_BOARD_AUDIO_CAPACITY, &first));
    CHECK(first > 0 && first < BH_BOARD_AUDIO_CAPACITY);
    CHECK(bh_board_run_until(a, 200000, 1, 1) == BH_BOARD_INVALID_ARGUMENT);
    OK(bh_board_set_buttons(b, BH_BOARD_FORWARD));
    ADVANCE(b, 300000);
    CHECK(player(b, 736, BH_BOARD_FORWARD) && player(a, 640, 0));
    OK(bh_board_get_state(a, &sa));
    CHECK(sa.buttons == 0 && sa.deadline_us == 200000 && !sa.audio_pending);
    OK(bh_board_set_buttons(a, BH_BOARD_FORWARD));
    ADVANCE(a, 300000);
    CHECK(player(a, 736, BH_BOARD_FORWARD));
    OK(bh_board_get_state(a, &sa));
    OK(bh_board_get_state(b, &sb));
    CHECK(!strcmp(sa.lock_sha256, sb.lock_sha256));
    CHECK(sa.ticks > 0 && sa.ticks == sb.ticks && sa.boundary_ns == sb.boundary_ns);
    CHECK(sa.deadline_us == 300000 && sa.boundary_ns >= 300000000);
    CHECK(sa.controls_reads && sa.controls_reads == sb.controls_reads);
    CHECK(sa.publications && sa.publications == sb.publications);
    CHECK(sa.last_publication_ns == sb.last_publication_ns && sa.last_publication_ns < sa.boundary_ns);

    OK(bh_board_read_rgb24(a, NULL, 0, &bytes));
    CHECK(bytes == sizeof(frame_a));
    CHECK(bh_board_read_rgb24(a, frame_a, 1, &bytes) == BH_BOARD_BUFFER_TOO_SMALL);
    CHECK(bytes == sizeof(frame_a) && !frame_a[0]);
    OK(bh_board_read_rgb24(a, frame_a, sizeof(frame_a), &bytes));
    OK(bh_board_read_rgb24(b, frame_b, sizeof(frame_b), &bytes));
    CHECK(nonzero(frame_a, bytes) && !memcmp(frame_a, frame_b, bytes));
    OK(bh_board_read_pcm(b, NULL, 0, &total));
    CHECK(total == sb.audio_pending && total == 13230 && total > first);
    CHECK(bh_board_read_pcm(b, pcm_b, total - 1, &second) == BH_BOARD_BUFFER_TOO_SMALL && second == total);
    OK(bh_board_read_pcm(b, pcm_b, BH_BOARD_AUDIO_CAPACITY, &total));
    OK(bh_board_read_pcm(a, pcm_a + first, BH_BOARD_AUDIO_CAPACITY - first, &second));
    CHECK(total == first + second && nonzero(pcm_a, total * sizeof(*pcm_a)));
    CHECK(!memcmp(pcm_a, pcm_b, total * sizeof(*pcm_a)));
    OK(bh_board_read_pcm(b, NULL, 0, &bytes));
    CHECK(!bytes);

    /* A physical write affects only this session. Restore before resuming. */
    OK(bh_board_read_bank(b, "3do.dram_2m", 0x10000, frame_b, 4));
    OK(bh_board_write_bank(b, "3do.dram_2m", 0x10000, "\x78\x56\x34\x12", 4));
    CHECK(guest_word(b, 0x10000, 0x12345678) && guest_word(a, 0x10000, 736));
    OK(bh_board_write_bank(b, "3do.dram_2m", 0x10000, frame_b, 4));
    OK(bh_board_set_idle_range(b, "3do.cpu_arm60", 0x1ffffc, 0x200000));
    OK(bh_board_set_run_flags(b, BH_BOARD_RUN_WARP_IDLE | BH_BOARD_RUN_SKIP_MEDIA));
    OK(bh_board_set_buttons(b, 0));
    ADVANCE(b, 370000);
    OK(bh_board_get_state(b, &sb));
    CHECK(!sb.audio_pending && sb.publications > sa.publications && player(b, 736, 0));
    OK(bh_board_read_pcm(b, NULL, 0, &bytes));
    CHECK(!bytes);
    OK(bh_board_read_rgb24(b, frame_b, sizeof(frame_b), &bytes));
    CHECK(bytes == sizeof(frame_b) && nonzero(frame_b, bytes));
    OK(bh_board_set_run_flags(b, 0));

    OK(bh_board_set_buttons(a, 0));
    ADVANCE(a, 370000);
    CHECK(player(a, 736, 0));
    /* Keep the 70 ms already pending, then queue another full second.
       Refuse a new step without dispatching even one instruction. */
    ADVANCE(a, 1370000);
    OK(bh_board_get_state(a, &sa));
    CHECK(sa.audio_pending >= BH_BOARD_AUDIO_RATE);
    CHECK(bh_board_run_until(a, 1371000, 100000000, 30000) == BH_BOARD_DRAIN_AUDIO);
    OK(bh_board_get_state(a, &sb));
    CHECK(sb.ticks == sa.ticks && sb.deadline_us == sa.deadline_us);
    OK(bh_board_read_pcm(a, pcm_a, BH_BOARD_AUDIO_CAPACITY, &bytes));
    CHECK(bytes == sa.audio_pending);
    ADVANCE(a, 1371000);
    CHECK(bh_board_run_until(b, 400000, 1, 30000) == BH_BOARD_TICK_LIMIT);
    CHECK(*bh_board_last_error(b));
    CHECK(bh_board_run_until(b, 400000, 100000000, 30000) == BH_BOARD_TICK_LIMIT);
    CHECK(bh_board_set_run_flags(b, 0) == BH_BOARD_TICK_LIMIT);
    CHECK(bh_board_set_idle_range(b, "3do.cpu_arm60", 0, 4) == BH_BOARD_TICK_LIMIT);
    CHECK(bh_board_write_bank(b, "3do.dram_2m", 0, frame_b, 4) == BH_BOARD_TICK_LIMIT);
    OK(bh_board_get_state(b, &sb));
    CHECK(sb.terminal_result == BH_BOARD_TICK_LIMIT && sb.deadline_us == 370000);
    printf("Board %s matched at 300000 us, %zu samples, %zu RGB bytes\n",
           sa.lock_sha256, total, sizeof(frame_a));
    result = 0;
cleanup:
    bh_board_close(a);
    bh_board_close(b);
    return result;
}
