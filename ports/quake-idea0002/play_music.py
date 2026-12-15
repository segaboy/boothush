"""Assemble the interactive Sluice score for boards v8 through v10.

The ARM60 writes a door level at shared RAM +$600 and one effect command
at +$601. Wait for the latter to clear before posting the next command.
The 68000 counts accepted effects in a big-endian long at +$604.
"""
from hashlib import sha256
import json
from pathlib import Path
import struct

from guest_asm import Asm68k
from score_instruments import DEVICE_IDS, SPC_ARAM, SPC_ARAM_OFFSET
from undertow import STATE, emit_player, score_ports


# Frequency in Hz, level, shape (0 FM, 1 saw, 2 pulse), length in ms.
# The score uses voice 0. The effects share voice 1 and preempt each other.
EFFECTS = {
    1: ((880, 160, 0, 55), (1319, 135, 0, 100)),                    # pickup
    2: ((659, 130, 2, 15), (330, 120, 1, 22), (165, 90, 1, 25)),   # pulse
    3: ((147, 190, 1, 40), (98, 165, 2, 50), (73, 140, 1, 65)),    # damage
    4: ((587, 165, 0, 95), (740, 165, 0, 95), (880, 165, 0, 95),
        (1175, 165, 0, 160), (1175, 80, 0, 140)),                   # victory
}


def _effects(a, abi):
    """D6 points to the next effect step or zero. D7 holds its deadline."""
    base = abi["m68k_work_ram_base"]
    timer = abi["m68k_timer_us"]
    port = abi["m68k_sound_ports"]["3do.clio_dspp"] + 8
    a.label("effects")
    a.move_b_abs_dn(base + 0x601, 0)
    a.bcc("beq", "resume")
    a.move_b_imm_abs(0, base + 0x601)
    for command in EFFECTS:
        a.cmpi_b(command, 0)
        a.bcc("bne", f"skip_{command}")
        a.movea_l_label(f"effect_{command}", 0)
        a.move_l_an_dn(0, 6)
        a.move_l_abs_dn(base + 0x604, 1)
        a.addq_l(1, 1)
        a.move_l_dn_abs(1, base + 0x604)
        a.bcc("bra", "start_effect")
        a.label(f"skip_{command}")
    a.label("resume")
    a.tst_l(6)
    a.bcc("beq", "return")
    a.moveq(0, 0)
    a.bcc("bra", "read_timer")
    a.label("start_effect")
    a.moveq(1, 0)
    a.label("read_timer")
    a.move_w_abs_dn(timer + 2, 1)
    a.w(0x4841, text="SWAP D1")
    a.move_w_abs_dn(timer, 1)
    a.move_w_abs_dn(timer + 2, 2)
    a.w(0x4841, text="SWAP D1")
    a.cmp_w(1, 2)
    a.bcc("bne", "read_timer")
    a.w(0x4841, text="SWAP D1")
    a.tst_l(0)
    a.bcc("bne", "next_step")
    a.move_l_dn_dn(1, 2)
    a.sub_l(7, 2)
    a.bcc("bmi", "return")
    a.label("next_step")
    a.movea_l_dn(6, 0)
    a.move_l_postinc_dn(0, 7)
    a.bcc("beq", "end_effect")
    a.add_l(1, 7)
    for offset in range(4):
        a.move_b_postinc_dn(0, 2)
        a.move_b_dn_abs(2, port + offset)
    a.move_l_an_dn(0, 6)
    a.bcc("bra", "return")
    a.label("end_effect")
    a.move_b_imm_abs(0, port + 3)
    a.moveq(0, 6)
    a.label("return")
    a.rts()
    for command, notes in EFFECTS.items():
        a.label(f"effect_{command}")
        for hz, level, wave, ms in notes:
            a.emit_bytes(struct.pack(">IBBBB", ms * 1000, hz & 255, hz >> 8, level, 0x80 | wave))
        a.emit_bytes(bytes(4))  # zero duration releases the effect voice


def _conductor(abi, ensemble, score=None, second_score=None):
    timer = abi["m68k_timer_us"]
    door = abi["m68k_work_ram_base"] + 0x600
    a = Asm68k()
    a.reset_vectors(abi["m68k_work_ram_base"] + abi["m68k_work_ram_size"] - 4, "start")
    a.label("start")
    a.moveq(0, 6)
    a.label("poll")
    if second_score:
        from relay_workers import emit_bridge
        emit_bridge(a, abi)
    # The ARM60 publishes a single byte. Compare it with the last accepted
    # level so a held door state does not continually restart the score.
    a.moveq(0, 0)
    a.move_b_abs_dn(door, 0)
    a.move_l_abs_dn(STATE + 12, 1)
    a.cmp_l(1, 0)
    a.bcc("beq", "dispatch")
    a.move_l_dn_abs(0, STATE + 12)
    if ensemble:
        # Leave enough guest time for the SPC700 to observe note-off
        # even when the new downbeat repeats the previous pitch.
        a.move_b_imm_abs(0x80, score_ports(abi)["snes.dsp_sdsp"])
        a.moveq(12, 5)
        a.label("release_wait")
        a.moveq(0, 2)
        a.w(0x84FC, 1, text="DIVU.W #1,D2")
        a.dbra(5, "release_wait")
    if second_score:
        # One byte selects both the level and its gate entrance atomically.
        a.cmpi_b(2, 0)
        a.bcc("blt", "sluice")
        a.movea_l_label("relay_music_start", 0)
        a.bcc("beq", "restart")
        a.movea_l_label("relay_music_gate", 0)
        a.bcc("bra", "restart")
        a.label("sluice")
    a.movea_l_label("music_start", 0)
    a.tst_b(0)
    a.bcc("beq", "restart")
    a.movea_l_label("music_gate", 0)
    a.label("restart")
    a.move_l_an_dn(0, 2)
    a.move_l_dn_abs(2, STATE)

    # Rebase the first packet on this transition, including after the
    # 32-bit timer wraps. Retry if the low word carried during the read.
    a.label("rebase")
    a.move_w_abs_dn(timer + 2, 0)
    a.move_w_dn_abs(0, STATE + 4)
    a.move_w_abs_dn(timer, 1)
    a.move_w_dn_abs(1, STATE + 6)
    a.move_w_abs_dn(timer + 2, 1)
    a.cmp_w(0, 1)
    a.bcc("bne", "rebase")

    a.label("dispatch")
    a.bsr("music_poll")
    a.bsr("effects")
    # Spend the idle interval in a bounded DIVU/DBRA loop, polling far
    # more often than the score's shortest 29.3 ms packet interval.
    a.moveq(20, 5)
    a.moveq(0, 0)
    a.label("delay")
    a.w(0x80FC, 1, text="DIVU.W #1,D0")
    a.dbra(5, "delay")
    a.bcc("bra", "poll")

    _effects(a, abi)
    # Direct mode uses v6 packet encoding with the current board addresses.
    timing = {} if score is None else dict(notes=score["notes"], pulses=score["pulses"],
                                           duration_us=score["duration_us"])
    emit_player(a, abi if ensemble else dict(abi, version=6), shared=False,
                second_score=second_score, **timing)
    return a.link()


def add_music(directory: Path, manifest: dict, contract: dict, ensemble=False, campaign=False):
    """Add the 68000 conductor and either six mailbox players or one BRR payload."""
    abi = contract["guest_abi"]
    if abi["version"] not in (8, 9, 10):
        raise ValueError("interactive Sluice music requires the v8 to v10 play interface")
    def add_image(name, payload, **fields):
        with (directory / name).open("xb") as output:
            output.write(payload)
        manifest["images"].append(dict(fields, path=name, sha256=sha256(payload).hexdigest()))

    score = notes = None
    if abi["version"] >= 9:
        from mountain_king import arrange
        score = arrange()
        notes = score["notes"]
        with (directory / "score.json").open("x", encoding="utf-8") as output:
            json.dump(score, output, indent=2)
            output.write("\n")
    second = None
    if campaign:
        from relay_music import arrange as relay_theme
        second = relay_theme()
        notes = notes + second["notes"]
        with (directory / "relay-score.json").open("x", encoding="utf-8") as output:
            json.dump(second, output, indent=2)
            output.write("\n")
    mailbox_parts = score_ports(abi) if ensemble else {}
    direct = [part for part in DEVICE_IDS if part not in mailbox_parts]
    add_image("play_music.rom", _conductor(abi, ensemble, score, second),
              target_id="genesis.boot_rom_128k", extra_audio_ids=direct)
    if ensemble:
        from score_dsp import configure_dsp
        from score_spc import configure_spc
        from score_z80 import add_z80_workers, configure_genesis

        start = len(manifest["images"])
        add_z80_workers(manifest, directory, notes)
        configure_genesis(manifest, directory, notes)
        configure_dsp(manifest, directory, notes)
        configure_spc(manifest, directory, abi, notes)
        for image in manifest["images"][start:]:
            image["sha256"] = sha256((directory / image["path"]).read_bytes()).hexdigest()
    else:
        add_image("play_music.brr", SPC_ARAM, target_id="snes.aram_64k", offset=SPC_ARAM_OFFSET, data_only=True)

    # Preserve the direct score's relative levels, with some extra master
    # headroom for lingering release tails across a door or reset cue.
    manifest["mix_q8"] = {
        "master": 1536,
        "3do.clio_dspp": 218, "n64.ai": 230, "snes.dsp_sdsp": 295,
        "sega32x.pwm_audio": 180, "ps1.spu": 448, "atari2600.tia_audio": 125,
        "atari7800.tia_audio": 210, "nes.addon_vrc7": 372, "sms.addon_ym2413": 372,
        "genesis.fm_ym2612": 320, "genesis.psg_sn76489": 144, "nes.apu_2a03": 192,
    }
    if score:
        manifest["mix_q8"].update({"snes.dsp_sdsp": 472, "nes.addon_vrc7": 448,
                                    "sms.addon_ym2413": 448, "ps1.spu": 310})
