"""Ode to Joy, arranged for the second level of Tideworks.

Only the public-domain melody is borrowed. All pitches, articulations and
instrument assignments are entered here. See docs/idea0002-music.md.
"""
from score_instruments import DEVICE_IDS

# Two phrases in D major. The first rests on E, the repeat resolves to D.
# Each pair gives a pitch and its duration in eighth notes, including
# the release gap needed to retrigger the same pitch on the SPC700.
PHRASE = (
    ((66, 2), (66, 2), (67, 2), (69, 2)),
    ((69, 2), (67, 2), (66, 2), (64, 2)),
    ((62, 2), (62, 2), (64, 2), (66, 2)),
)
QUESTION = ((66, 3), (64, 1), (64, 4))
ANSWER = ((64, 3), (62, 1), (62, 4))

# Two half-bar voicings per measure, each a bass and three arpeggio notes.
D = (38, 50, 54, 57)
A = (33, 49, 52, 57)
G = (31, 47, 50, 55)
BM = (35, 47, 50, 54)
EM = (40, 52, 55, 59)
CHORDS = ((D, A), (A, D), (G, D), (BM, A),
          (D, G), (A, BM), (G, EM), (A, D))
PULSES = 512
BPM = 128
DURATION_US = 15_000_000


def arrange():
    notes = []
    for bar, harmony in enumerate(CHORDS):
        full = bar >= 4
        measure = bar % 4

        def put(part, at, pitch, hold, level):
            if at < 0 or hold < 1 or at + hold > 64:
                raise ValueError((bar, at, part, hold))
            notes.append((bar * 64 + at, part, pitch, hold, level))

        # The S-DSP carries both phrases. The VRC7 plays in unison at first,
        # then the S-DSP moves up an octave against the same brass line.
        line = PHRASE[measure] if measure < 3 else (ANSWER if full else QUESTION)
        at = 0
        for pitch, eighths in line:
            length = eighths * 8 - 2
            put("snes.dsp_sdsp", at, pitch + (12 if full else 0), length,
                11 if at % 32 == 0 else 9)
            put("nes.addon_vrc7", at, pitch, length - 1, 14)
            put("n64.ai", at, pitch - 12, length - 2, 8)
            if full:
                put("nes.apu_2a03", at + 1, pitch + 12, length - 2, 3)
                put("nes.addon_vrc6", at + 2, pitch, 3, 4)
            at += eighths * 8

        for half, (bass, low, mid, high) in enumerate(harmony):
            t = half * 32
            # Bass on the downbeat, an answering octave and a rising chime.
            put("3do.clio_dspp", t, bass, 19, 10)
            put("genesis.fm_ym2612", t + 1, bass + 12, 9, 12)
            put("neogeo.fm_ym2610", t + 16, bass + 12, 10, 8)
            put("saturn.scsp_fh1", t + 4, mid, 19, 6)
            put("dreamcast.aica_dsp", t + 8, high, 6, 4)
            put("sms.addon_ym2413", t + 8, mid + 12, 7, 9)
            put("segacd.pcm_rf5c164", t + 24, low, 5, 4)
            put("jaguar.jerry_asic", t + 25, mid, 4, 3)
            put("nes.addon_mmc5", t + 26, high, 3, 3)
            if full or measure % 2:
                # Reverse the arpeggio on alternate half-bars.
                run = (high, mid, low) if half else (low, mid, high)
                for i, part in enumerate(("pce.psg_huc6280", "nes.addon_n163", "wsc.sphinx_audio")):
                    put(part, t + 5 + i * 8, run[i] + 12, 4, 5)
                put("gbc.apu_cgb" if half else "gameboy.apu_dmg", t + 28, high + 12, 2, 1)
            if full:
                # A short falling kick, bright offbeats and a layered backbeat.
                for i, pitch in enumerate((50, 38, 31)):
                    put("ps1.spu", t + i, pitch, 1, 12 - 2*i)
                put("sega32x.pwm_audio", t, 38, 3, 6)
                put("atari7800.addon_pokey", t + 8, 86, 1, 2)
                put("odyssey2.vdc_sound", t + 16, 48, 2, 4)
                put("atari2600.tia_audio", t + 16, 81, 1, 2)
                put("atari7800.tia_audio", t + 17, 78, 1, 2)
                put("atari2600.addon_dpc", t + 18, 62, 1, 2)
                put("lynx.mikey_audio", t + 24, 81, 1, 2)

        if full or measure == 3:
            # Pass a bell figure between nine square-wave voices. Keep a
            # single volume per pitch for the Genesis and Pocket Z80 tables.
            for i, part in enumerate(("intellivision.psg_8914", "nes.addon_sunsoft5b",
                                      "intellivision.addon_ecs_psg", "atari5200.pokey")):
                put(part, 3 + i*8, harmony[0][(1, 2, 3, 2)[i]], 3, 3)
            for i, part in enumerate(("genesis.psg_sn76489", "sms.psg_sn76489",
                                      "gamegear.psg_stereo", "colecovision.psg_sn76489",
                                      "ngpc.t6w28_psg")):
                put(part, 34 + i*6, harmony[1][(1, 2, 3, 2, 1)[i]] + 12, 3, 5)

    if {n[1] for n in notes} != set(DEVICE_IDS):
        raise ValueError("missing Ode to Joy part")
    return dict(title="Ode to Joy", composer="Ludwig van Beethoven",
                work="Symphony No. 9, Op. 125, IV", arrangement="Tideworks",
                meter="4/4", bpm=BPM, pulses=PULSES, duration_us=DURATION_US,
                gate_entry_pulse=PULSES//2, columns=["pulse", "source", "midi", "hold_pulses", "level"],
                notes=sorted(notes))
