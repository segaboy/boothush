# Undertow for The Sluice

The original score plays on the IDEA-0002 custom machine. Use **v7** for
the six sound CPU programs. V6 remains available for direct register tests.
The standalone preview needs neither game assets nor an audio device.

## Hear the score

Use a [guest-only build](idea0002-operator-guide.md) and fresh output paths.
All commands here run from the checkout in PowerShell.

```powershell
$bh = (Resolve-Path out/idea0002-audit-v6/boothush.exe).Path
$board = 'boards/idea0002-full-v7.lock.json'
python -B scripts/generate_idea0002_v7.py --boothush $bh --check
python -B ports/quake-idea0002/build_sluice_v6.py --version 7 --preview --out-dir out/undertow-ensemble
& $bh --machine custom --board $board --images out/undertow-ensemble/undertow.images.json --ticks 120000000 --until-us 14062500 --timeout-ms 60000 --evidence out/undertow-listen
```

Play `out/undertow-listen/mix.wav`. Each source also has its own mono
16-bit little-endian 44,100 Hz WAV. The builder writes a readable
`score.json` with pulse, device ID, nominal MIDI note, length in pulses
and level. The guest executes the compiled event list. There is no streamed
recording of the song. Oscillator tuning and timbre vary by model.

To check the waveform against each source independently, run the longer
verification below. It makes 38 bounded BootHush runs, keeps the baseline
and a JSON summary, then discards temporary replay and mute directories.
Use `--only-device snes.dsp_sdsp` for a partial check. The summary marks
whether all devices ran.

```powershell
python -B scripts/verify_idea0002_score.py --boothush $bh --images out/undertow-ensemble/undertow.images.json --output out/undertow-ensemble-check --lock $board --ticks 120000000 --jobs 3
```

The verifier checks replay, the declared lock and images, on-disk hashes,
sample counts, signal, clipping, missing samples and trace loss. Each mute
must zero just that stem, change the mix and preserve the other stems,
instruction counts and bus trace. These checks establish contribution to
this recording. The [progress log](idea0002-progress.md) records the build
and observed hashes.

## Score and performers

Eight bars of 15/16 at quarter note = 128 last 14.0625 seconds. Count
4 + 4 + 4 + 3 sixteenths. A short D and a longer E-flat open the melody.
The bass steps away from D while the arpeggio crosses the short final
group. Bar five climbs to A above the initial D. The last bar returns
through A and C-sharp. The 852 notes occupy 480 sixty-fourth-note pulses.
In [undertow.py](../ports/quake-idea0002/undertow.py) each instrument has
its own attack, release and position in the arrangement.

| V7 guest program | Score responsibility |
|---|---|
| Genesis 68000 | Conducts 448 timed packets and plays 30 sources directly, including YM2612 bass, falling PS1 SPU drum and staggered PCE, N163 and WonderSwan arpeggios |
| Genesis Z80 | SN76489 counterpoint on channel 0 alongside separate gate effects |
| Neo Geo Z80 | YM2610 inner harmony |
| Neo Geo Pocket Color Z80 | T6W28 high answering line |
| Saturn 68EC000 | SCSP sustained fifth |
| Dreamcast AICA ARM7 | Upper harmony on AICA |
| SNES SPC700 | S-DSP voice 1 plays the BRR melody, voice 0 handles the gate effect |

The 68000 polls a microsecond timer with a high-low-high read and retries
on rollover. It advances the deadline by the difference of rounded absolute
pulse times. Register writes within a packet take successive bus transfers.
The mailbox players poll independently. They can observe a command later,
and a newer byte can replace an unread command. Inspect the trace and
replies before assuming a new workload meets its deadlines. S-DSP register
activity is available through the SPC700 counters.

## Trigger the second entrance

Use the sibling ClasSICK-Assets checkout and ARM LLVM tools described in
[ST018-PVS.md](../ports/quake-idea0002/ST018-PVS.md). The regression suite
uses an independent generated fixture WAD. The commands below use local
artwork, which stays outside Git.

```powershell
python -B ports/quake-idea0002/build_sluice_v6.py --version 7 --out-dir out/undertow-ensemble-game
$scene = @('--machine','custom','--board',$board,'--images','out/undertow-ensemble-game/sluice_v7.images.json',
  '--input','out/undertow-ensemble-game/input_area_b.json','--ticks','68000000','--until-us','430000','--timeout-ms','60000',
  '--inspect-bank','genesis.work_ram_64k:0x500:20','--inspect-bank','genesis.work_ram_64k:0x18:4',
  '--inspect-bank','genesis.work_ram_64k:0x488:4','--inspect-bank','genesis.work_ram_64k:0x30:4',
  '--inspect-bank','genesis.work_ram_64k:0x428:8','--inspect-bank','genesis.work_ram_64k:0x1c:4','--video-fps','25')
& $bh @scene --evidence out/undertow-ensemble-scene-gate
& $bh @scene --evidence out/undertow-ensemble-scene-replay
& $bh @scene --evidence out/undertow-ensemble-scene-closed --overlay snes.st018_ram_16k:0x1010:01
```

The visibility result gates the HUD, SH-4 view and second musical entrance.
The first inspection is five big-endian 32-bit values at 0x100500, in order
the next packet pointer, deadline in microseconds, dispatch count, gate
restart flag and last dispatch time. Gate activation resets the pointer and
sets the flag. On the next poll the conductor jumps to pulse 240 and rebases
the clock. Packets 0 and 240 silence any sustained voices that should rest
at that entrance. The remaining inspections show the gate, visibility
reply, Genesis Z80 reply, two DSP-worker replies and SPC700 reply.

## Mixer contract

An optional `mix_q8` object in `boothush.guest_images.v1` sets integer
gains. For example, the following fragment halves the PSG and leaves
the master and all other inputs at unity before the board headroom rules.

```json
{"mix_q8":{"master":256,"genesis.psg_sn76489":128}}
```

The gain range is 0 through 1024 per clocked source and 0 through 4096
for the master. Unknown channels and non-integers are rejected. An omitted
gain means 256. The five base channels are TIA, S-DSP, YM2612, Genesis PSG
and NES APU. With more than eight extra channels, each extra channel has
a divisor of three. At five or more extras the master divisor is two.
For each sample BootHush sums `sample * gain / (256 * divisor)` in signed
64-bit arithmetic, applies the master using the same formula and clamps to
signed 16-bit. Divisions truncate toward zero. The preview uses a master of
1792. Sluice uses 320 to leave room for the gate and other actors.

`audio.mix` records the master, both divisors, pre-clamp peak, overrange
count and WAV statistics. `audio.stems` records individual gains and
sample accounting. A zero gain keeps the original stem available.
`--mute-audio ID` silences its captured stem as well. Neither redistributes
gain automatically. The mixer aligns each source to the run's longest
sample buffer with zero padding and reports any shortfall.

The shared board bus, timed command ports and several synthesis paths
are experimental. Some devices share simplified oscillators. A nonzero
stem does not establish chip-accurate FM, DSP execution, speaker response,
speech synthesis or a physical circuit. Gate effects can interrupt music
on shared registers. The music and scene tests exercise an original slice
of the port. No full Quake playthrough or hardware listening is claimed.
