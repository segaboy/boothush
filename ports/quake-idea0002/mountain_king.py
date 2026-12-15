"""Grieg, In the Hall of the Mountain King, Op. 46 No. 4.

A new B minor chip arrangement of the public-domain theme. All parts are
notes, with no recording, imported MIDI or third-party arrangement.
Historical edition and credits are in docs/idea0002-music.md.
"""
from score_instruments import DEVICE_IDS

# Eighth-note positions. An empty slot sustains the preceding note.
# The chromatic answer spells E sharp as MIDI 65.
THEME = (
    (59, 61, 62, 64, 66, 62, 66, None),
    (65, 61, 65, None, 64, 60, 64, None),
    (59, 61, 62, 64, 66, 62, 66, 71),
    (69, 66, 62, 66, 69, None, None, None),
)
# Two independently voiced half-bars, bass, inner and upper.
HARMONY = (
    ((35, 50, 54), (42, 50, 59)),
    ((37, 53, 56), (36, 52, 55)),
    ((35, 50, 54), (42, 50, 59)),
    ((38, 54, 57), (33, 52, 61)),
)
PULSES = 512
BPM = 128
DURATION_US = 15_000_000


def arrange():
    notes = []
    for bar in range(8):
        full = bar >= 4
        measure = bar % 4

        def put(part, at, pitch, hold, level):
            if at < 0 or hold < 1 or at + hold > 64:
                raise ValueError((bar, at, part, hold))
            notes.append((bar*64 + at, part, pitch, hold, level))

        melody = list(THEME[measure])
        if bar == 7:  # close on B, then turn around on the dominant
            melody = [71, 66, 62, 66, 71, None, 66, None]
        for i, pitch in enumerate(melody):
            if pitch is None:
                continue
            ticks = next((j for j in range(i+1, 8) if melody[j] is not None), 8) - i
            length = ticks*8 - (2 if full else 3)
            # A rounded low entrance, then a bright octave after the key gate.
            put("snes.dsp_sdsp", i*8, pitch + (12 if full else 0), length,
                11 if i in (0, 4) else 9)
            put("sms.addon_ym2413" if measure & 1 else "nes.addon_vrc7",
                i*8, pitch, length, 14)
            put("n64.ai", i*8, pitch-12, length, 9)
            if full:
                put("nes.apu_2a03", i*8, pitch+12, length-1, 3)
                put("nes.addon_vrc6", i*8+1, pitch, 3, 4)
            if ticks > 1:
                put("nes.addon_mmc5", i*8+8, pitch, 3, 3)

        for half, (bass, inner, high) in enumerate(HARMONY[measure]):
            if bar == 7:
                bass, inner, high = (35, 50, 54) if not half else (42, 49, 58)
            at = half*32
            # The bassoon line needs space. Low pizzicato on the beat,
            # bellows on the offbeats, a short answer between lead attacks.
            put("3do.clio_dspp", at, bass, 13, 12)
            put("genesis.fm_ym2612", at, bass+12, 9, 13)
            put("neogeo.fm_ym2610", at+16, bass+12, 8, 8)
            put("saturn.scsp_fh1", at+8, high, 14, 6)
            put("dreamcast.aica_dsp", at+8, inner, 6, 4)
            put("segacd.pcm_rf5c164", at+24, bass+12, 5, 4)
            put("jaguar.jerry_asic", at+24, high, 4, 3)
            if full or measure in (1, 3):
                for j, part in enumerate(("pce.psg_huc6280", "nes.addon_n163", "wsc.sphinx_audio")):
                    put(part, at+18+j*4, (bass+12, inner, high)[j], 3, 5)
                put("gameboy.apu_dmg" if not half else "gbc.apu_cgb", at+30, high+12, 2, 1)
            if full:
                # A falling kick and two staggered metallic taps.
                for j, note in enumerate((47, 36, 30)):
                    put("ps1.spu", at+j, note, 1, 13-2*j)
                put("sega32x.pwm_audio", at, 35, 3, 6)
                put("atari2600.tia_audio", at+16, 83, 1, 2)
                put("atari7800.tia_audio", at+17, 78, 1, 2)
                put("odyssey2.vdc_sound", at+16, 47, 2, 4)
                put("atari2600.addon_dpc", at+18, 62, 1, 2)
                put("atari7800.addon_pokey", at+8, 83, 1, 2)
                put("lynx.mikey_audio", at+24, 78, 1, 2)

        # Divide one answering figure across the square-wave instruments.
        if full or measure == 3:
            for i, part in enumerate(("intellivision.psg_8914", "intellivision.addon_ecs_psg",
                                      "nes.addon_sunsoft5b", "atari5200.pokey")):
                put(part, 4+i*16, (54, 59, 54, 50)[i], 3, 3)
            for i, part in enumerate(("genesis.psg_sn76489", "sms.psg_sn76489",
                                      "gamegear.psg_stereo", "colecovision.psg_sn76489",
                                      "ngpc.t6w28_psg")):
                put(part, 38+i*5, (54, 59, 62, 59, 54)[i], 3, 5)
    if {n[1] for n in notes} != set(DEVICE_IDS):
        raise ValueError("missing Mountain King part")
    return dict(title="In the Hall of the Mountain King", composer="Edvard Grieg",
                work="Peer Gynt Suite No. 1, Op. 46, IV", arrangement="Tideworks",
                meter="4/4", bpm=BPM, pulses=PULSES, duration_us=DURATION_US,
                gate_entry_pulse=PULSES//2, columns=["pulse", "source", "midi", "hold_pulses", "level"],
                notes=sorted(notes))
