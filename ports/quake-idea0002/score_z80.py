"""Assemble the v7 Undertow mailbox players for the board's Z80A cores.

The 68000 writes a held command. Zero is idle, 1..127 are pitches used by
the corresponding part and 0x80 releases the voice. A repeated command stays
latched. Send idle or note-off between identical attacks. The mailbox has no
FIFO. The Neo Geo and Pocket players echo each handled command. Genesis
reserves 1 and 2 for effects and only acknowledges those, with 0x51/0x52.
"""
import hashlib
from pathlib import Path

from guest_asm import AsmZ80
from score_instruments import voice


WORKERS = {
    "neogeo.fm_ym2610": ("neogeo.cpu_z80a", "neogeo.z80_ram_2k", 2048),
    "ngpc.t6w28_psg": ("ngpc.cpu_z80a", "ngpc.z80_ram_4k", 4096),
}
GENESIS_PSG = "genesis.psg_sn76489"
GENESIS_PORTS = {GENESIS_PSG: 0x400025}
GENESIS_OVERLAY = "genesis.z80_sram_8k:0x206:9f"
GENESIS_EFFECT = 0x1f00
MAILBOX = 0x5000
SOUND = 0x6000
LAST_COMMAND = 0x00ff
INDEX = 0x0100
PACKETS = 0x0200
NOTE_OFF = 0x80

# The third register write of the first note sets the level for both parts.
# Change that byte only, leaving the Z80 instructions and ACKs intact.
SILENCE_OVERLAYS = {
    "neogeo.fm_ym2610": "neogeo.z80_ram_2k:0x206:00",
    "ngpc.t6w28_psg": "ngpc.z80_ram_4k:0x206:9f",
}


def _tables(part, score):
    levels = {}
    first_note = 3 if part == GENESIS_PSG else 1
    aperture = 64 if part == "neogeo.fm_ym2610" else 1
    for _, instrument, note, _, gain in score:
        if instrument != part:
            continue
        if not first_note <= note <= 127 or levels.setdefault(note, gain) != gain:
            raise ValueError(f"{part} cannot encode note {note} and gain {gain} in one byte")
    if not levels:
        raise ValueError(f"missing score part {part}")
    # One indexed byte per possible command. FF means unsupported. Packets
    # occupy one page and contain a count followed by register/value pairs.
    index = bytearray([0xff] * 256)
    packets = bytearray()
    for note, level in [*levels.items(), (None, 1)]:
        writes = voice(part, note, level)
        if not writes or len(packets) + 1 + 2 * len(writes) > 256:
            raise ValueError(f"{part} register table exceeds the Z80 page")
        index[NOTE_OFF if note is None else note] = len(packets)
        packets.append(len(writes))
        for register, width, value in writes:
            if width != 1 or not 0 <= register < aperture:
                raise ValueError(f"{part} write outside Z80 sound aperture")
            packets.extend((register, value))
    return index + packets


def _release_effect(a):
    # DE counts polling iterations, including while score bytes are held.
    # Channel 0 belongs to Undertow. Mute only channels 1, 2 and noise.
    a.emit([0x7a, 0xb3], "LD A,D / OR E")
    a.jr_z("receive")
    a.emit([0x1b, 0x7a, 0xb3], "DEC DE / LD A,D / OR E")
    a.jr_nz("receive")
    for value in (0xbf, 0xdf, 0xff):
        a.psg_write(value)
    a.label("receive")


def _effects(a, mailbox):
    # The original gate ACKs remain readable after a score command. Use the
    # PSG alone here, so the 68000 can write YM2612 register pairs atomically
    # with respect to this Z80. Release durations are approximate guest time.
    for command, duration, writes in (
        (1, 1700, (0xa8, 0x1a, 0xb8, 0xdf, 0xff)),  # ambient hum
        (2, 4000, (0xa0, 0x0e, 0xb3, 0xc2, 0x0b, 0xd4, 0xe5, 0xf9)),  # gate chord
    ):
        a.label(f"effect{command}")
        a.ld_mem_a(GENESIS_EFFECT)
        for value in writes:
            a.psg_write(value)
        a.ld_de_imm(duration)
        a.ld_a_imm(0x50 + command)
        a.ld_mem_a(mailbox)
        a.jp("poll")


def _player(part, size, score):
    genesis = part == GENESIS_PSG
    mailbox = 0x6000 if genesis else MAILBOX
    a = AsmZ80(max_size=size)
    a.di()
    a.ld_sp_imm(size - 2)
    if genesis:
        a.ld_de_imm(0)
    else:
        a.ld_d_imm(SOUND >> 8)
    a.ld_c_imm(0)
    a.label("poll")
    if genesis:
        _release_effect(a)
    a.ld_a_mem(mailbox)
    a.emit([0xb9], "CP C")
    a.jr_z("poll")
    a.emit([0x4f], "LD C,A")  # Retain command across the register loop.
    a.or_a()
    a.jr_z("poll")           # Idle rearms the edge detector.
    if genesis:
        for command in (1, 2):
            a.cp_imm(command)
            a.jp_z(f"effect{command}")
    a.ld_hl_imm(INDEX)
    a.emit([0x6f], "LD L,A")
    a.ld_a_hl()
    a.cp_imm(0xff)
    a.jr_z("poll")           # Unassigned pitches do not write or ACK.
    a.ld_hl_imm(PACKETS)
    a.emit([0x6f], "LD L,A")
    a.emit([0x46], "LD B,(HL)")
    a.label("write")
    a.inc_hl()
    if not genesis:
        a.emit([0x5e], "LD E,(HL)")
    a.inc_hl()
    a.ld_a_hl()
    if genesis:
        a.ld_mem_a(0x7f11)  # One PSG port. Keep DE for the effect duration.
    else:
        a.emit([0x12], "LD (DE),A")
    a.djnz("write")
    a.emit([0x79], "LD A,C")
    a.ld_mem_a(LAST_COMMAND)
    if not genesis:
        a.ld_mem_a(mailbox)
    a.jr("poll")
    if genesis:
        _effects(a, mailbox)
    if a.pc > LAST_COMMAND:
        raise ValueError("Z80 score player overlaps its status byte")
    a.emit(bytes(INDEX - a.pc))
    a.emit(_tables(part, score))
    return a.link()


def add_z80_workers(manifest, directory, score=None):
    """Append both players. Existing Sluice audio owners keep their clocks."""
    from undertow import compose

    if score is None:
        score = compose()
    images = manifest["images"]
    paired = {image.get("paired_audio_id") for image in images}
    for part, (cpu, bank, size) in WORKERS.items():
        path = Path(directory) / (cpu.replace(".", "_") + "_score.bin")
        program = _player(part, size, score)
        with path.open("xb") as output:
            output.write(program)
        image = {"target_id": bank, "path": path.name, "offset": 0, "cpu_id": cpu,
                 "entry_pc": 0, "init_sp": size - 2}
        if part not in paired:
            image["paired_audio_id"] = part
        images.append(image)


def configure_genesis(manifest, directory, score=None):
    """Install the v7 Genesis player without overwriting the legacy binary."""
    from undertow import compose

    images = manifest["images"]
    bank = "genesis.z80_sram_8k"
    existing = [img for img in images if img["target_id"] == bank and not img.get("data_only")]
    if len(existing) > 1:
        raise ValueError("ambiguous Genesis Z80 driver")
    path = Path(directory) / "genesis_z80_score.bin"
    program = _player(GENESIS_PSG, 8192, compose() if score is None else score)
    with path.open("xb") as output:
        output.write(program)
    if existing:
        image = existing[0]
    else:
        image = {"target_id": bank}
        images.append(image)
    image.update(path=path.name, offset=0, entry_pc=0)
    if "sha256" in image:
        image["sha256"] = hashlib.sha256(program).hexdigest()
