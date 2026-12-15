"""Undertow, an original 15/16 cue for The Sluice. Assemble register events, never PCM."""
from collections import defaultdict
import struct

from score_instruments import DEVICE_IDS, voice

# One pulse is a 64th note. Eight bars at 128 BPM, grouped 4+4+4+3 sixteenths.
PULSES = 480
DURATION_US = 14_062_500
STATE = 0x100500  # next packet, deadline, packets played, gate restarts, last dispatch (five longs)
# D minor with a flat second. Bar five is the gate entry. The last A leads back to D.
CHORDS = ((38, 53, 57, 64), (39, 55, 58, 62), (36, 51, 55, 62), (34, 50, 53, 60),
          (38, 53, 57, 62), (31, 50, 58, 65), (39, 55, 58, 62), (33, 49, 55, 58))
# The first two notes form the short-long "knock". A displaced answer crosses
# the last group of three. Entries are sixteenth, MIDI pitch and hold in pulses.
MELODY = (
    ((0, 74, 5), (2, 75, 13), (6, 69, 6), (8, 72, 9), (12, 65, 8)),
    ((1, 67, 10), (5, 70, 5), (7, 74, 14), (12, 75, 5), (14, 74, 3)),
    ((0, 72, 6), (2, 67, 12), (6, 63, 6), (8, 62, 13), (13, 60, 5)),
    ((0, 65, 15), (5, 62, 6), (7, 60, 4), (9, 58, 9), (13, 69, 5)),
    ((0, 74, 5), (2, 75, 12), (5, 77, 5), (7, 81, 12), (11, 77, 6), (13, 74, 6)),
    ((0, 79, 14), (4, 77, 6), (6, 74, 12), (10, 70, 6), (12, 67, 9)),
    ((0, 75, 6), (2, 74, 9), (5, 70, 6), (7, 67, 9), (10, 65, 4), (12, 63, 11)),
    ((0, 64, 11), (3, 70, 4), (5, 69, 13), (9, 64, 6), (11, 61, 5), (13, 57, 5)),
)


def compose():
    notes = []
    for bar, (root, third, fifth, top) in enumerate(CHORDS):
        def play(part, start, pitch, hold, gain):
            if start < 0 or hold < 1 or start + hold > 60:
                raise ValueError((bar, part, start, hold))
            notes.append((bar * 60 + start, part, pitch, hold, gain))

        # Dark fundamental, syncopated eighths and a short, falling drum.
        play("3do.clio_dspp", 0, root - 12, 46, 15)
        play("n64.ai", 2, root, 38, 10)
        for beat in (0, 12, 24, 32, 44, 48, 56):
            pitch = root + (12 if beat in (12, 44) else 7 if beat == 56 else 0)
            play("genesis.fm_ym2612", beat, pitch, 4 if beat >= 44 else 8, 14 if beat % 16 == 0 else 11)
            play("nes.addon_vrc6", beat, pitch + 12, 3, 5)
        for hit in ((0, 12, 32, 44) if bar % 2 == 0 else (0, 20, 28, 40, 52)):
            for step, pitch in enumerate((47, 34, 30)):
                play("ps1.spu", hit + step, pitch, 1, 15 - 2 * step)
            play("sega32x.pwm_audio", hit, 34, 2, 8)
        # Short metallic attacks leave space between the heavy downbeats.
        for hit in (16, 48):
            play("atari2600.tia_audio", hit, 83, 1, 3)
            play("atari7800.tia_audio", hit + 1, 76, 1, 3)
            play("odyssey2.vdc_sound", hit, 47, 3, 6)
            play("atari2600.addon_dpc", hit + 2, 62, 2, 5)
        for hit in (0, 8, 16, 24, 32, 40, 48, 54):
            play("atari7800.addon_pokey", hit, 86 if hit % 16 else 81, 1, 3)
            play("lynx.mikey_audio", hit + 2, 74, 1, 4)

        # Slow fifths and a descending inner voice under the melody.
        play("saturn.scsp_fh1", 0, fifth, 47, 10)
        play("neogeo.fm_ym2610", 5, third, 36, 9)
        play("dreamcast.aica_dsp", 16, top, 21, 6)
        play("jaguar.jerry_asic", 32, root + 12, 20, 5)
        play("segacd.pcm_rf5c164", 42, fifth - 12, 14, 7)
        play("nes.addon_mmc5", 48, root + 12, 7, 4)
        play("intellivision.addon_ecs_psg", 1, top, 7, 5)
        play("intellivision.psg_8914", 9, fifth, 5, 4)
        play("nes.addon_sunsoft5b", 17, third, 6, 4)
        play("atari5200.pokey", 25, root + 12, 5, 4)
        tones = (root + 12, fifth, top, third + 12, top, fifth, root + 12, fifth, third)
        for i, pulse in enumerate((0, 6, 12, 18, 24, 30, 36, 42, 48)):
            pitch = tones[i] + (12 if bar >= 4 and i % 3 == 2 else 0)
            play(("pce.psg_huc6280", "nes.addon_n163", "wsc.sphinx_audio")[i % 3], pulse, pitch, 5, 9)
            play(("gameboy.apu_dmg", "gbc.apu_cgb")[i % 2], pulse + 3, pitch + 12, 2, 2)
        # Counterpoint in five different PSG colours. Each has its own entry.
        for part, pulse, pitch in (("genesis.psg_sn76489", 6, top), ("sms.psg_sn76489", 14, fifth),
                                   ("gamegear.psg_stereo", 22, third), ("colecovision.psg_sn76489", 38, fifth),
                                   ("ngpc.t6w28_psg", 46, top)):
            play(part, pulse, pitch + 12, 3, 6 if pulse == 6 else 9)
        for i, (step, pitch, length) in enumerate(MELODY[bar]):
            play("snes.dsp_sdsp", step * 4, pitch, length, 11 if i == 0 else 9)
            play("sms.addon_ym2413" if bar % 2 else "nes.addon_vrc7", step * 4,
                 pitch - 12, length, 13)
            if step + 2 < 15:
                play("nes.apu_2a03", step * 4 + 5, pitch, min(3, length), 2)
    if {n[1] for n in notes} != set(DEVICE_IDS):
        raise ValueError("score and installed sound processors disagree")
    return sorted(notes)


def emit_player(a, abi, shared, *, notes=None, pulses=PULSES, duration_us=DURATION_US,
                second_score=None):
    """68000 poll routine, clobbers D0-D5 and A0-A1. Each packet begins with a delta and DBRA count."""
    timer = abi["m68k_timer_us"]
    ports = abi["m68k_sound_ports"]
    mailboxes = score_ports(abi)
    if set(ports) != set(DEVICE_IDS):
        raise ValueError("sound bus mismatch")
    a.label("music_poll")
    a.move_w_abs_dn(timer + 2, 0)
    a.w(0x4840, text="SWAP D0")
    a.move_w_abs_dn(timer, 0)
    a.move_w_abs_dn(timer + 2, 1)
    a.w(0x4840, text="SWAP D0")
    a.cmp_w(1, 0)
    a.bcc("bne", "music_poll")
    a.w(0x4840, text="SWAP D0")
    a.move_l_abs_dn(STATE, 2)
    a.tst_l(2)
    a.bcc("bne", "music_due")
    a.movea_l_label("music_start", 0)
    if shared:
        a.move_l_abs_dn(STATE + 12, 1)
        a.tst_l(1)
        a.bcc("beq", "music_init")
        a.movea_l_label("music_gate", 0)
        a.label("music_init")
    a.move_l_an_dn(0, 2)
    a.move_l_dn_abs(0, STATE + 4)
    a.label("music_due")
    a.move_l_abs_dn(STATE + 4, 1)
    a.move_l_dn_dn(0, 3)
    a.sub_l(1, 3)
    a.bcc("bmi", "music_return")  # signed modular deadline comparison across timer wrap
    a.move_l_dn_abs(0, STATE + 16)
    a.movea_l_dn(2, 0)
    a.move_l_postinc_dn(0, 3)
    a.add_l(3, 1)
    a.move_l_dn_abs(1, STATE + 4)
    a.move_w_postinc_dn(0, 4)
    a.label("music_write")
    a.move_l_postinc_dn(0, 2)
    a.move_w_postinc_dn(0, 3)
    a.movea_l_dn(2, 1)
    a.tst_l(2)
    a.bcc("bmi", "music_word")
    a.move_b_dn_ind(3, 1)
    a.bcc("bra", "music_next")
    a.label("music_word")
    # Strip the width marker before issuing a word transfer.
    a.andi_l(0x00ffffff, 2)
    a.movea_l_dn(2, 1)
    a.move_w_dn_ind(3, 1)
    a.label("music_next")
    a.dbra(4, "music_write")
    a.move_l_postinc_dn(0, 2)  # explicit next pointer, including the loop
    a.move_l_dn_abs(2, STATE)
    a.move_l_abs_dn(STATE + 8, 2)
    a.addq_l(1, 2)
    a.move_l_dn_abs(2, STATE + 8)
    a.label("music_return")
    a.rts()

    _packets(a, ports, mailboxes, shared, notes, pulses, duration_us, "")
    if second_score is not None:
        _packets(a, ports, mailboxes, shared, second_score["notes"], second_score["pulses"],
                 second_score["duration_us"], "relay_")


def _packets(a, ports, mailboxes, shared, notes, pulses, duration_us, prefix):
    events = defaultdict(dict)
    ends = {}
    for pulse, part, note, hold, gain in compose() if notes is None else notes:
        if pulse<0 or hold<1 or pulse+hold>pulses:
            raise ValueError("note outside score")
        if pulse < ends.get(part, 0):
            raise ValueError(f"overlap at {pulse} on {part}")
        events[pulse][part] = (note, gain)
        ends[part] = pulse + hold
        events[pulse + hold][part] = (None, 1)
    events.pop(pulses, None)
    if 0 not in events or pulses // 2 not in events:
        raise ValueError("missing score entrance")
    times = sorted(events)
    def us(pulse):
        return (pulse * duration_us + pulses // 2) // pulses
    for index, pulse in enumerate(times):
        if pulse == 0:
            a.label(prefix + "music_start")
        if pulse == pulses // 2:
            a.label(prefix + "music_gate")
        a.label(prefix + f"packet_{index}")
        frame = events[pulse]
        if pulse in (0, pulses // 2):
            # Reset stale notes on loop and the alternate entrance.
            frame = {d: frame.get(d, (None, 1)) for d in DEVICE_IDS}
        writes = []
        for device, (pitch, volume) in sorted(frame.items()):
            if device in mailboxes:
                command = 0x80 if pitch is None else pitch
                if device == "snes.dsp_sdsp" and volume == 11:
                    command |= 0x80
                writes.append(struct.pack(">IH", mailboxes[device], command))
                continue
            for offset, width, data in voice(device, pitch, volume, shared=shared):
                address = ports[device] + offset
                writes.append(struct.pack(">IH", address | ((width - 1) << 31), data))
        following = times[index + 1] if index + 1 < len(times) else pulses
        a.emit_bytes(struct.pack(">IH", us(following) - us(pulse), len(writes) - 1) + b"".join(writes))
        a.fixups.append((len(a.buf), "abs32", prefix + f"packet_{(index + 1) % len(times)}", a.pc))
        a.emit_bytes(bytes(4))


def score_ports(abi):
    if abi["version"] == 6:
        return {}
    from score_dsp import PORTS as dsp
    from score_spc import PORTS as spc
    from score_z80 import GENESIS_PORTS
    ports = {**abi["m68k_score_mailboxes"], **dsp, **spc, **GENESIS_PORTS}
    if (len(ports) != 6 or len(set(ports.values())) != 6 or
            GENESIS_PORTS["genesis.psg_sn76489"] != abi["m68k_z80_mbox_addr"] or
            not set(dsp.values()).issubset(abi["m68k_v4_mbox_addrs"]) or
            spc["snes.dsp_sdsp"] != abi["m68k_spc_port_addrs"][1]):
        raise ValueError("unexpected score mailbox layout")
    return ports


def sluice_music(a, abi, position):
    if position == "loop":
        a.bsr("music_poll")
    elif position == "gate":
        if abi["version"] == 7:
            # Both entrances begin on accented D. Release before the HUD redraw
            # so the SPC700 sees an edge even if the opening D is still held.
            a.move_b_imm_abs(0x80, score_ports(abi)["snes.dsp_sdsp"])
        # Rebase the alternate entrance on the next poll after the HUD and gate effects.
        a.move_l_imm_abs(0, STATE)
        a.move_l_imm_abs(1, STATE + 12)
    elif position == "end":
        emit_player(a, abi, True)
    else:
        raise ValueError(position)
