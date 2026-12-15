"""Translate one note per device into 68000 writes for the IDEA-0002 score.

The registers and tuning below follow the BootHush board models, including
their diagnostic oscillators. These are not native-console music drivers.
No host PCM is produced. Load SPC_ARAM once as data_only into snes.aram_64k.
"""
from __future__ import annotations

# Original BRR loop. Directory entry 0 points to the single block immediately
# after it. Shift 11, filter 0, loop+end, 16 signed nibbles rising and falling.
SPC_ARAM_OFFSET = 0x1000
SPC_ARAM = bytes.fromhex("04 10 04 10 B3 02 46 76 42 0E CA 9A CE")

# The Sluice SPC700 driver owns voice 0, DIR page 4 entry 0, its sample
# at $1000 and the echo ring at $4000. Insert these two spans into the
# assembled ARAM, or load them as data_only segments after that image.
SHARED_SPC_DIR_OFFSET = 0x0404
SHARED_SPC_BRR_OFFSET = 0x2000
SHARED_SPC_DIR = SHARED_SPC_BRR_OFFSET.to_bytes(2, "little") * 2
SHARED_SPC_BRR = SPC_ARAM[4:]

# Each console DSP uses the shared diagnostic voice model in board_audio_extra.h.
# Control bits 0-1 select FM-like, saw or square respectively.
_DSP = {
    "3do.clio_dspp": 0, "dreamcast.aica_dsp": 1, "jaguar.jerry_asic": 1,
    "n64.ai": 0, "neogeo.fm_ym2610": 0, "nes.addon_mmc5": 2,
    "saturn.scsp_fh1": 0, "segacd.pcm_rf5c164": 1,
}
_SN = {
    "colecovision.psg_sn76489": 3579545, "gamegear.psg_stereo": 3579545,
    "genesis.psg_sn76489": 3579545, "ngpc.t6w28_psg": 3072000, "sms.psg_sn76489": 3579545,
}
_AY = {"intellivision.psg_8914": 894886, "intellivision.addon_ecs_psg": 894886,
       "nes.addon_sunsoft5b": 1789773}
_TIA = ("atari2600.tia_audio", "atari7800.tia_audio")
_POKEY = ("atari5200.pokey", "atari7800.addon_pokey")
_WAVE = ("nes.addon_n163", "pce.psg_huc6280", "wsc.sphinx_audio")
_OPLL = {"sms.addon_ym2413": 2, "nes.addon_vrc7": 5}
_GB = ("gameboy.apu_dmg", "gbc.apu_cgb")
DEVICE_IDS = tuple(sorted((
    *_DSP, *_SN, *_AY, *_TIA, *_POKEY, *_WAVE, *_OPLL, *_GB,
    "atari2600.addon_dpc", "genesis.fm_ym2612", "lynx.mikey_audio",
    "nes.addon_vrc6", "nes.apu_2a03", "odyssey2.vdc_sound",
    "ps1.spu", "sega32x.pwm_audio", "snes.dsp_sdsp",
)))


def _bytes(*pairs):
    return [(reg, 1, data) for reg, data in pairs]


def _latched(*pairs):
    return [write for reg, data in pairs for write in ((0, 1, reg), (1, 1, data))]


def _fold(hz, low, high):
    """Transpose whole octaves to fit a finite register range."""
    while hz < low:
        hz *= 2
    while hz > high:
        hz /= 2
    return hz


def _period(hz, clock, maximum, minimum=1):
    return round(clock / _fold(hz, clock / maximum, clock / minimum))


def _fm(hz, rate, bits, scale):
    # Use the lowest block that accommodates this pitch for finer resolution.
    limit = (1 << bits) - 1
    hz = _fold(hz, rate / (1 << scale), limit * rate / (1 << (scale - 7)))
    for block in range(8):
        fnum = round(hz * (1 << (scale - block)) / rate)
        if fnum <= limit:
            return fnum & 255, (block << (bits - 8)) | (fnum >> 8)
    raise ValueError("FM pitch out of range")


def voice(device_id: str, midi: int | None, volume: int = 10, *, shared: bool = False) -> list[tuple[int, int, int]]:
    """Return (byte offset, width, value) in order for one voice.

    None requests note-off. The PS1 reverb and NES filter can leave a tail.
    Pitches use A4 = 440 Hz, octave folding and nearest register values.
    Volume is 1..15, device-relative. PWM and DPC have fixed output levels.
    All mappings use byte offsets and the board's legacy low-byte-first DSP
    windows. Only PWM and SPU use 16-bit transfers.
    With shared=True the S-DSP uses voice 1 after the Sluice SPC700 driver
    sets the global volume and directory. Other devices keep their mappings.
    """
    if device_id not in DEVICE_IDS:
        raise ValueError(f"unknown score device {device_id!r}")
    if type(volume) is not int or not 1 <= volume <= 15:
        raise ValueError("volume must be an integer in 1..15")
    if midi is not None and (type(midi) is not int or not 0 <= midi <= 127):
        raise ValueError("MIDI note must be an integer in 0..127 or None")
    off = midi is None
    hz = 440 * 2 ** ((midi - 69) / 12) if not off else 0
    if device_id in _DSP:
        if off:
            return _bytes((3, 0))
        f = round(_fold(hz, 21, 65535))
        return _bytes((0, f & 255), (1, f >> 8), (2, volume * 16), (3, 0x80 | _DSP[device_id]))
    if device_id in _SN:
        if off:
            return _bytes((0, 0x9F))
        p = _period(hz, _SN[device_id] / 32, 1023, 2)
        return _bytes((0, 0x80 | (p & 15)), (0, p >> 4), (0, 0x90 | (15 - volume)))
    if device_id in _AY:
        if off:
            return _bytes((11, 0))
        p = _period(hz, _AY[device_id] / 16, 4095)
        return _bytes((0, p & 255), (4, p >> 8), (8, 0x3E), (11, volume))
    if device_id in _TIA:
        if off:
            return _bytes((0x19, 0))
        # Mode 4 toggles on every expiry. The model's TIA is loud per step.
        p = _period(hz, 31400 / 2, 32)
        return _bytes((0x15, 4), (0x17, p - 1), (0x19, (volume + 4) // 5))
    if device_id in _POKEY:
        if off:
            return _bytes((3, 0))
        # AUDCTL joins channels 1+2 at master clock. High channel toggles
        # once per (16-bit divisor + 7) ticks. STIMER restarts the pair.
        p = _period(hz, 1789773 / 2, 65535 + 7, 7) - 7
        return _bytes((8, 0x50), (0, p & 255), (2, p >> 8), (3, 0xA0 | volume), (9, 0))
    if device_id in _WAVE:
        if off:
            return _bytes((4, 0))
        p = _period(hz, 111860, 4095, 17)
        return _bytes((0, 0), (2, p & 255), (3, p >> 8), (4, 0x80 | (volume * 2)))
    if device_id in _OPLL:
        if off:
            return _latched((0x20, 0))
        lo, hi = _fm(hz, 49716, 9, 19)
        patch = (_OPLL[device_id] << 4) | (15 - volume)
        return _latched((0x30, patch), (0x10, lo), (0x20, hi | 0x10))
    if device_id == "genesis.fm_ym2612":
        if off:
            return _latched((0x28, 0), (0x48, 127))
        lo, hi = _fm(hz, 53267.04, 11, 20)
        # Key off first for a fresh envelope. High FNUM must precede low.
        return _latched((0x28, 0), (0x40, 16), (0x48, 40 - 2 * volume),
                        (0xA4, hi), (0xA0, lo), (0x28, 0xF0))
    if device_id in _GB:
        if off:
            return _bytes((0x26, 0))
        p = 2048 - _period(hz, 131072, 2048)
        return _bytes((0x26, 0x80), (0x11, 0x80), (0x12, volume << 4),
                      (0x13, p & 255), (0x14, 0x80 | (p >> 8)))
    if device_id == "nes.apu_2a03":
        if off:
            return _bytes((0x15, 0))
        p = _period(hz, 1789773 / 16, 2048, 9) - 1
        # Halt length, constant volume, 50% pulse. Negate disables positive
        # sweep overflow muting at low pitches even with sweep disabled.
        return _bytes((0x15, 1), (0, 0xB0 | volume), (1, 8), (2, p & 255), (3, p >> 8))
    if device_id == "nes.addon_vrc6":
        if off:
            return _bytes((2, 0))
        p = _period(hz, 111860, 4096) - 1
        return _bytes((0, 0x70 | volume), (1, p & 255), (2, 0x80 | (p >> 8)))
    if device_id == "atari2600.addon_dpc":
        if off:
            return _bytes((3, 0))
        return _bytes((0, _period(hz, 20000, 256) - 1), (3, 1))
    if device_id == "lynx.mikey_audio":
        if off:
            return _bytes((5, 0))
        return _bytes((0, volume * 6), (4, _period(hz, 62500, 256) - 1), (5, 8))
    if device_id == "odyssey2.vdc_sound":
        if off:
            return _bytes((3, 0))
        # Balanced shift-register patterns with a half-period dividing 12.
        hz = _fold(hz, 983 / 24, 3933 / 2)
        choices = [(clock / (2 * n), mode, n) for clock, mode in ((983, 0), (3933, 0x20))
                   for n in (1, 2, 3, 4, 6, 12)]
        _, mode, n = min(choices, key=lambda item: abs(item[0] - hz))
        bits = sum(((1 << n) - 1) << shift for shift in range(0, 24, 2 * n))
        return _bytes((0, bits & 255), (1, (bits >> 8) & 255), (2, bits >> 16), (3, 0x80 | mode | volume))
    if device_id == "sega32x.pwm_audio":
        if off:
            return [(0, 2, 0)]
        return [(2, 2, _period(hz, 220000, 65535, 33)), (8, 2, 512), (0, 2, 5)]
    if device_id == "ps1.spu":
        if off:
            return [(0x18C, 2, 1), (0, 2, 0), (2, 2, 0)]
        # The diagnostic SPU model uses 220 Hz at pitch 0x1000, no ADPCM.
        pitch = round(_fold(hz, 220 / 4096, 220 * 16383 / 4096) * 4096 / 220)
        return [(0, 2, volume * 1024), (2, 2, volume * 1024), (4, 2, pitch), (0x188, 2, 1)]
    if device_id == "snes.dsp_sdsp":
        if off:
            return _bytes((0x5C, 2 if shared else 1))
        unit = 32000 / (16 * 4096)
        pitch = round(_fold(hz, unit, 16383 * unit) / unit)
        if shared:
            return _bytes((0x14, 1), (0x10, volume * 3), (0x11, volume * 3),
                          (0x12, pitch & 255), (0x13, pitch >> 8), (0x4C, 2))
        return _bytes((0x5C, 0), (0x5D, SPC_ARAM_OFFSET >> 8), (4, 0),
                      (0x0C, 96), (0x1C, 96), (0, volume * 3), (1, volume * 3),
                      (2, pitch & 255), (3, pitch >> 8), (0x4C, 1))
    raise ValueError(f"missing voice driver for {device_id}")
