# IDEA-0002 Progress & Handoff

## 2026-12-15 Runtime mainboards and host API

The [machine specification](machines.md) and [editor SDK](machine-sdk.md)
use existing, hash-checked board locks as expandable inventories. The v17
reference fingerprint is
`ccd62e0b46571c147eb3a003a2752845d5a98f9e26393ccba72623d0a9082c54`.
All 26 donor selections and each of the 39 implemented processors exposing
a toolchain contract resolved independently. These are structural tests.
The reference reports 229 implemented entries of 254. The separate v10
campaign results below apply to that older board.

In the [guest examples](../examples/machine_guests.py), the Atari guest
reached physical offset `0xffffff`. The NES guest drove an SN76489 and
YM2612 without the donor CPUs, producing 3,695 samples per captured stem.
No listening test was performed. The six-CPU example returned `46` and
`66` hex for initial bytes `41` and `61`. Physical inspections show the
intermediate requests and responses. The [ship example](machine-player.md)
produced identical final RGB bytes through CLI replay and C host input.
These checks used model time and synthetic input.

Windows Release with LLVM-MinGW, Ninja, guest-only mode and the optional
music-loop test passed all 46 CTest targets. Python discovery inside that
run reported 462 tests including 31 skips for optional inputs, host-specific
paths and separately registered checks. The suite exposed a v15 regression
in reuse of Saturn low RAM. The older PS1 transplant fixture passes again.
The [installed C API](board-api.md) was also checked with a standalone CMake
consumer. At 300,000 µs two v10 guest sessions agreed on 13,230 PCM samples
and 230,400 RGB bytes. The full test pass used the following commands with
the local optional test inputs and toolchain on PATH.

```powershell
cmake -S . -B out/idea0002-audit-v6 -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DBOOTHUSH_GUEST_ONLY=ON -DBOOTHUSH_TEST_MUSIC_LOOP=ON
cmake --build out/idea0002-audit-v6 -j 5
ctest --test-dir out/idea0002-audit-v6 -j 3 --output-on-failure --output-log out/machine-final.log
```

The new [host build jobs](../.github/workflows/build.yml) run a smaller
board-focused suite for each platform. Keep that result distinct from
the full local regression above.

## 2026-12-15 Tideworks campaign on v10

The [play guide](idea0002-tideworks.md) covers The Sluice and Relay,
including [the exact capture and mix commands](idea0002-tideworks.md#reproduce-the-campaign).
The unchanged v10 board ran **12 processors and 15 memory banks** in the
campaign, up from nine and twelve. The Master System Z80A remembers the
two pads, the Atari 5200 6502C times the electric floor and the Game Boy
LR35902 charges the sentry. These are existing board processors running
new programs. The catalog remains at 222 of 254 registered backends.
The three processors poll during The Sluice. They receive gameplay
requests in Relay. Each returned 237 replies in the longer walkthrough.

The second original BSP29 level has 164 surfaces. The game changes levels
without rebooting, holds the last published image while it reloads and
rebuilds the ST018's surface index. The [GPU](idea0002-ps1-gpu.md) now
blends variable rectangles. The new score card, sentry and grid indicators
use the average mode. The shared Genesis conductor changes the score from
Grieg to Beethoven without replacing the six sound processor programs.

| Windows guest-only qualification | Result |
| --- | --- |
| Two cold boots, 29.9 seconds each | 936 matching files per capture, including the trace, manifest and all WAVs |
| Walkthrough | 40 of 40 input changes delivered, 443 polls, stage wins at ticks 167 and 236, 100 life |
| Rendering | 887 publications, 896 timed samples, 577 distinct sample images, zero drops |
| Guest timing | Load 38,645 µs in the 200,001 µs slot, worst publication 21,134 µs, zero late frames |
| Device traffic | 564,318 ARM60 and 1,169,051 ST018 GP0 words, 34 uploads, 242,582 triangles, 157,397 rectangles |
| Execution | 274,861,306 instructions, 8,744 trace records, zero faults or trace drops |
| Extended audio | 1,318,590 samples, peak 20,544, 36 active stems, no padding, clipping or truncation |
| Hidden Win32 CLI | Both exits, 273 polls, 547 publications, no replay events or sound device |

The WAV sum matched the captured mix exactly. Muting each of the 36 sources
in separate stream runs changed PCM with matching processor, input and
inspection results. All 36 stems had signal in both the first 12.5 seconds
and the interval from 12.6 to 29.9 seconds. The 15 post-gate melody attacks
matched the strongest pitch classes of the mix. The S-DSP lead was one
octave above the mix peaks. This check compared the 44.1 kHz WAV against
MIDI pitches 42–85 over 6,550 samples starting 35 ms after each SPC command.
A 7.9 second excerpt received an audio review through the model. No human
listening, physical hardware measurement or interactive playtest was done.

The synthetic CTest campaign uses a fixture WAD and records a separate
10 Hz capture through both levels. It checks the intermission, score switch,
images, traces, all 36 WAVs, deadline, mailbox contents and both exits.
Removing one worker at a time stops with error 31, 32 or 33. Invalid charge
46 stops with error 34. A masked Z80 latch prevents victory at the same exit
position. Shortening the Atari period or disabling Game Boy tracking removes
20 damage in the respective controls. The direct route wins on tick 156.
A separate packaged run reached B before A and won at tick 178. Another
returned from Relay to a fresh Sluice and opened its gate.

The generic board fast path now covers eligible plain Game Boy and 6502
RAM and the first byte of simple worker mailboxes. It retains wait states,
read counts and traced writes. Integer nanosecond conversion uses 64 bits
when the product fits and falls back to 128 bits. On the same pre-final
campaign images, a 29.9 second stream check took 40.34 s before these
changes and 21.82 s afterward, with identical result JSON. These single
headless timings depend on host load. Live presentation speed is unmeasured.

All 30 Windows CTest targets passed, including the long music loop. Python
discovery ran 384 cases with 28 optional skips. The Linux Makefile includes
the headless Relay test. Native Linux execution remains unverified here.
The Windows tests use a hidden build of the BootHush CLI for injected
messages. Only that test binary accepts the campaign input switch.

```powershell
cmake --build out/idea0002-audit-v6 -j 5
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -j 3 --output-log out/campaign-ctest.log
& ./out/idea0002-audit-v6/boothush_board_window_test.exe --test-campaign --machine custom --board out/Tideworks-Campaign/idea0002-full-v10.lock.json --images out/Tideworks-Campaign/tideworks.images.json --play-window --ticks 200000000 --timeout-ms 75000 --until-us 20000000 --inspect-bank 3do.dram_2m:0x10000:156 --inspect-bank 3do.dram_2m:0x10100:4 --inspect-bank 3do.dram_2m:0x10140:76
```

| Local input or output | SHA-256 |
| --- | --- |
| v10 lock | `19e550bd61975f976b59750e822ac9e2ff08c5bf6cbe1c2a3c5fb5935698c129` |
| Packaged Windows BootHush | `596d8964996d43dfd20c1780eac68d5241c8b9feb4b6346d53def6f07b04619c` |
| ClasSICK WAD | `d0d8316cbb0de6d39bf51c2da13332a160f84b0f2928498aa095d512746a080e` |
| Relay BSP29 | `c6f03eea1b7d895abbfdcb7001f720d9857bef784cf7e661ee0da974576f3393` |
| ARM60 image | `cd8f3eb312d6c204816e428b751955bc93b304831334e13a9367aa3d41a8a8a3` |
| ST018 worker | `f9865e764e2cd7134c4f88b295cfeaa946a10734aa76fec7514c41c8b51591b3` |
| Guest image manifest | `32f1c9b1d4ac71bf786e4c0620ceedd2783a106ca119bd788ee8ec355cbd376d` |
| Walkthrough input | `353199b67fdbabe7b8921111309007fe66ef7bd115c8f7aecb71c3add788ee1b` |
| Both walkthrough manifests | `cf78bc49057ce3e75b5592f22f2ef79613bc87e22ef8a196a53f31c609777b18` |
| Walkthrough PCM | `584cfc44a3b2950dce36aead3529c00e317842664b3beac6a6d06dfe56bc959e` |

Remaining limits include axial levels, one opponent per level, partial
QuakeC and collision support, approximate sound devices and synchronous
GPU timing. Full engine bring-up, general maps, further processor work
and the remaining 32 unimplemented backends are open. No full-board
qualification or new catalog-wide game-proven count is claimed.

## 2026-12-15 v10 Tideworks GPU

[Play and reproduce the run](idea0002-tideworks.md) with the
[CPU-fed PS1 GPU](idea0002-ps1-gpu.md). The new catalog registers one
additional backend, reaching 222 of 254 records. The other 32 remain
unimplemented. All earlier locks are unchanged. This game uses nine
processor masters and twelve active memory banks. The ST018 now indexes
the BSP in Dreamcast main RAM and sends world primitives to the GPU.
PS1 VRAM holds the textures, HUD and display. Dreamcast VRAM still has
its v9 mapping but sees no traffic on this route. This milestone does
not establish full-board qualification.

| Measurement over the same 12 seconds | v9 | v10 |
| --- | ---: | ---: |
| World samples across × down | 80 × 104 | 320 × 208 |
| Guest image including HUD | 160 × 120 | 320 × 240 |
| Control polls | 177 | 177 |
| Completed publications | 178 | 356 |
| Scheduled samples before stop | 179 | 359 |
| Distinct sampled images including startup | 120 | 242 |
| Guest instructions | 144,572,208 | 92,916,998 |
| Peak worker time in microseconds | 59,081 | 14,915 |

Both v10 walkthroughs consumed 16 input transitions, won at simulation
tick 167 with 100 health, one jump and two landings, and matched across
all 399 files. Peak time from scheduled start through publication was
16,486 µs with zero late frames, lost samples or trace drops. The last
scheduled sample observed publication 355. The stop image holds 356.
The ARM60 sent 213,063 GP0 words and the ST018 sent 450,392. The device
counted 93,603 triangles, 60,204 rectangles and 15 uploads. It read
27,340,800 display pixels. GPU command cost is synchronous with CPU
writes. This accounting excludes independent GPU and scanout timing.
The stream check took 9.76 seconds of wall time for 12 seconds of
guest time in one local run. Live window throughput remains unmeasured.

The direct test won at tick 109, showing 219 distinct samples in 244
captures. The first move advanced player X from 640 to 688 while the
camera first showed 664 and then 688. The test checks detail inside
two-pixel pairs, a changed palette with unchanged state and instruments,
and missing worker error 30. Separate guest probes cover texture page
and palette changes, clipping, display ownership, masks and bus faults.
The packaged images also won via hidden Win32 input with 114 polls,
229 publications and no scheduled input. No human play or listening
test was performed.

The full Grieg walkthrough reconstructed exactly from all 36 stems.
Each isolated mute changed the stream without changing the input,
processor or inspected game state. The unmuted stream matched the
529,200-sample mix. Peak amplitude was 22,191 with no clipping.

All 29 guest-only CTest targets passed on Windows, including the long
music loop. Python discovery covered 381 cases with 28 skips. The two
GPU tests passed again after tightening the native detail check. Linux
uses the same board sources and automatic header dependencies. WSL
denied access on this machine, so native Linux execution is unverified.

```powershell
cmake --build out/idea0002-audit-v6 -j 5
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -j 3 --output-log out/v10-ctest.log
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -R 'tideworks_video|tideworks_gpu' -j 2
& ./out/idea0002-audit-v6/boothush_board_window_test.exe --machine custom --board out/Tideworks-GPU/idea0002-full-v10.lock.json --images out/Tideworks-GPU/tideworks.images.json --play-window --ticks 200000000 --timeout-ms 55000 --until-us 9000000 --inspect-bank 3do.dram_2m:0x10000:108 --inspect-bank 3do.dram_2m:0x10140:76
```

| Local input or output | SHA-256 |
| --- | --- |
| v10 lock | `19e550bd61975f976b59750e822ac9e2ff08c5bf6cbe1c2a3c5fb5935698c129` |
| Packaged Windows BootHush | `909623a734a3459fd5a20789f559dbe95f41755d45b995f50ce6cfb7cfe4a235` |
| ClasSICK WAD | `d0d8316cbb0de6d39bf51c2da13332a160f84b0f2928498aa095d512746a080e` |
| BSP29 | `35e436980e9c859a5f02d269e51d1df45a8c330f05687808ef8518b6e916e00b` |
| ARM60 image | `d58f55a0def532237d1368f7350e0ba6b8daa34824c8afebf74544dc790e4087` |
| ST018 worker | `6e092e8f7c94f3106a360efa5223a5d45b96cdf730aed2416fe6225271490d41` |
| Guest image manifest | `69365f0e02ab3b13b69b460881286de4f728caffc9283f1db71ae00b5e84e887` |
| Walkthrough input | `496cdc71caaa486d9cc88ef68e1e82c4ca56092f472592f15805573b41fb8c59` |
| Both walkthrough manifests | `a6bc903c44f9ff7aaaae98029efa2a05af840cfed092047b186af59eb201525b` |
| Walkthrough PCM | `a12b6c6e4e101fd2ebedacf218f18b7809a4993ee338610fbfd1d86df7252aa5` |

## 2026-12-15 v9 Tideworks 3D

[Play and reproduce the level](idea0002-tideworks.md) with the
[Grieg arrangement](idea0002-music.md). The v9 lock extends v8 with three
ST018 memory routes and a jump bit. All earlier locks remain unchanged.
The inventory still has 254 records, 221 registered and 33 unimplemented
graphics devices. This run exercised nine CPU masters and twelve banks.
The evidence supports no new whole-board or physical fidelity claims.

The ARM60 loads the original BSP29 level and uses the floor polygons for
ground contact. Its walking logic adapts the ordering of the dry movement
path from Quake. The ST018 consumes leaf lists of 154 axial quads in 3DO
RAM, uses 45,760 bytes of Dreamcast main RAM and writes the world to
Dreamcast VRAM. The ARM60 finishes the HUD. A 250 ms deadline detects a
missing worker. Culling rectangles outside the view wedge brought maximum
worker time on the walkthrough down to 59,081 µs, within the 66,667 µs
tick. This is guest time. No frame deadlines were missed on this route.

Both 12-second walkthroughs executed 144,572,208 instructions, consumed
all 16 changes, published 178 frames and captured 179 timed samples with
120 distinct images. All 219 files matched byte for byte. The ARM60 won
with 100 health, one jump, two landings and peak Z of 205 at tick 167.
The direct route won at tick 109. Without J the same approach stopped
at Y 2224, Z 64. The packaged art also passed hidden Win32 input, restart,
victory and Escape with 114 control polls, 115 publications and zero replay
events. The renderer tests changed a BSP texture and observed a different
frame with identical player state, rejected invalid inputs at codes
20–28 and reported code 30 when the worker was removed.

Grieg's opening motif starts in B minor and returns with an octave
doubling at the gate. Each of 36 isolated mutes changed the stream
digest while preserving CPU, input and inspected state. The unmuted
stream matched the recorded mix. Both the walkthrough and uninterrupted
15-second cue reconstructed exactly from their 36 stems. Peaks were
22,743 and 21,963 respectively, with no clipping, sample loss or
truncation. A 15.2-second stream crossed the loop boundary and emitted
670,320 samples. The jump test checks the actual music mailbox and
compares the 13-note opening against spectral peaks in the mix after
the gate. No human play or listening test was performed.

All 27 guest-only CTest targets passed in split local runs, including
the long v7 music test. Python discovery ran 377 cases with 28 optional
skips. Run from the checkout root with the guest-only build and long
test enabled as described in the play guide.

```powershell
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -j 2 -R '^(tideworks_jump|idea0002_music_loop)$'
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -j 3 -E '^idea0002_music_loop$'
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -R '^tideworks_jump$'
```

| Local input or output | SHA-256 |
| --- | --- |
| v9 board lock | `d5a80c6cb4eab69e650188905501c092498ba95d4cb2a6962e397b6f6539925f` |
| Packaged Windows BootHush | `65df8edb468db9612a1e795b9d6e43e4fb35cfc81656a1420ad03b7125c443cc` |
| ClasSICK WAD | `d0d8316cbb0de6d39bf51c2da13332a160f84b0f2928498aa095d512746a080e` |
| BSP29 | `35e436980e9c859a5f02d269e51d1df45a8c330f05687808ef8518b6e916e00b` |
| ARM60 image | `b8a14f8d571af09a771c89df5628cd2036993f919474ba715162d71de2f6b981` |
| ST018 worker | `3754cd02b2007ea76a1cd53c5e5e3302239c75d6276f2141178d9e498e84ce17` |
| 68000 conductor | `d36655ba8b4086d5eb3fda1fd1c1c595af5c66b95ac3656aa3f89329f531450d` |
| Image manifest | `60949857aed8c9376ac4d85180cf1d5a5d23369497ca91324f67952f7d4f676a` |
| Walkthrough input | `496cdc71caaa486d9cc88ef68e1e82c4ca56092f472592f15805573b41fb8c59` |
| Both walkthrough manifests | `68ffd017e15c8b3f486746b17f0b8688ee21d869bc2ddac25d5cece8c9a76949` |
| Walkthrough PCM | `0651078df52530de64e0e9f47f2980ff9a7390e44e16e1ae651cd95c268ab2ed` |
| Uninterrupted music WAV | `ebbb1f2f96691a7c6dcecfdd588aac4d1814aaa82a92191753b1004b972a7c83` |

Future work includes non-axial surfaces, more complete collision and
enemy physics, lighting, general program execution and the unimplemented
video backends. The jump route tests the original level only.

## 2026-12-15 v8 Windows input and build checks

The new `tideworks_window` CTest target runs the game in a separate
hidden BootHush build. Frame-driven Win32 messages control the guest
through its normal registers. Synthetic focus loss released a held
direction, an unfocused turn was ignored, and a restart tap reached the
guest. In a separate run using the packaged ClasSICK art, 113 control
reads and zero scheduled replay events led to victory and an Escape close
after 114 frame publications. The test leaves the HWND hidden,
simulates focus and suppresses the sound device. Human play remains
unverified. The [guide](idea0002-tideworks.md) records the exact commands.

The manual active-profile link now includes winmm. The two fresh builds
produced identical SHA-256
`e884b26589ed3cf41503aeec0a2746e8144eb218900e8f06036953036ae19137`.
The pinned x64 media archive was reused unchanged. Two missing initializer
warnings in the Mac transfer monitor were resolved with explicit zero
address and length, preserving the disabled initial filter. Neither clean
build emitted compiler warnings. The first twin, the rebuilt regular
CLI and a second packaged run each matched all 219 original walkthrough
evidence files byte for byte.

The final guest-only Windows suite passed 25/25 CTest targets in
247.67 seconds. Python discovery ran 372 cases with 28 optional skips.
Two 61.200306-second exploratory runs with 137 events, including two
restarts, produced identical complete JSON results. A three-minute
idle stream published 2,700 frames and 7,938,000 samples, with 64,471
trace records and none dropped. At similar rates a longer session will
reach the 65,536-row trace cap. Check the dropped count in the result.

## 2026-12-15 v8 Tideworks

Run [the playable level](idea0002-tideworks.md) for the current port.
The new lock is `e9c56bafb8274e3813445859cd2b8088bee9d8e4788184ceb7477b1bd6aa0a23`.
The existing ARM60 runs the freestanding C guest, including Quake PVS,
axial BSP collision, entity loading and an interpreter for the level's
two original interaction functions. A separate 68000 and six music CPUs
drive the 36-source score and effects. This guest uses eight of the 35
masters exercised by the v7 scene. The other masters remain available
in v7. Keep that qualification separate.

The two 12-second local ClasSICK runs produced the same manifest SHA-256
`8e5b888a7f4cb542024b8a49fb6660c778f4a0f5c118ca0ec024b680a9486622`.
Both reached the exit after 161 simulation ticks and 847 interpreted
statements. All 13 control changes arrived. The guest published 180 frames
and the sampler stored 179 with 122 distinct images. There were 4,452
retained trace records and no trace or video drops. The mix contained
529,200 samples with no clipping. See the play guide for exact commands,
artwork identity, limitations and failure tests.

The mixed WAV SHA-256 was
`f69b875fd10d23411e48c47fd544bcbd42a54e138810e0104850c5a8a317296c`.
The streaming hash matched the WAV payload. Each of 36 independent
source mutes changed that hash with identical CPU results, sampled
banks, input accounting and stop reason. The 31-second headless idle
stream produced 465 frames and 1,367,100 samples in 19.76 wall seconds on
the test machine. This measurement excludes display and audio devices.
The 12-second mix was reviewed from a resampled capture. Physical input,
speaker playback and silicon accuracy remain unverified.

Windows Release passed all 24 guest-only CTest targets including the
long music test. Discovery ran 372 Python tests with 28 optional skips.
The two board translation units passed a warning-enabled Clang syntax
check. The non-Windows paths also passed a syntax check using the
installed C++ library. Native Linux verification remains open because
WSL returned access denied on this host.

The additional bridge is board glue. The ledger records 221 backend
registrations among 254 entries, including helpers, and 33 absent video
backends. No new `game_proven` promotions. Full engine rendering, physics,
general QuakeC support, chip fidelity and full-board qualification remain open.

## 2026-12-14 v7 complete scene loop

The [long run](idea0002-music.md#run-through-the-loop) reproduced two
14.25-second Sluice boots using the local ClasSICK WAD. Manifest SHA-256
`87980f5287f123b486dd1ec4b373c6350b28cb01fa48a81e370b1e048af797d0`
matched across boots. Both runs delivered the one scheduled input. Each
executed 899,602,374 instructions on 35 masters and captured 170 frames
at 12 fps. Two distinct images show the scene before and after the gate.
The trace accounted for 1,760,258 events in 6,836 rows with 1,753,422
repeated polls summarized. No trace rows or frames dropped.

The first long run exposed one missed attack. Two identical command
bytes spanned the gate. Releasing the held note before the redraw
restored a fresh attack. In the corrected runs, 89 SPC700 replies
matched 89 commands. Key-ons totaled 46, including the gate. The
bar-five command at 102,430,312 ns recurred at 14,165,018,915 ns,
88,603 ns later than its ideal return. This measures guest bus writes,
not analog output latency. All 36 stems had signal, no dropped or
padded samples and zero clipping. The 628,425-sample mix peaked at
14,249. Independent integer reconstruction also matched the earlier
standalone preview and all 36 individual mute hashes.

| Corrected run artifact | SHA-256 |
|---|---|
| Release BootHush | `f5f7109573c1434b2e673eec34fe5832828ae88b19ae39e315c044ebc668dea1` |
| Guest images manifest | `78a2a87c556a49919a5af4126ecb7e89c1d77e4f3499fd64d7080edf94c1f622` |
| Local WAD | `d0d8316cbb0de6d39bf51c2da13332a160f84b0f2928498aa095d512746a080e` |
| 68000 guest | `1a5e424ab531e1331bffc6a186158e83e11f5dca811941a0dc6b3da878877874` |
| Scene WAV | `a6daf3886b6fd6e26b658ab98307da01dd03e8698e097d86d47e465999e2cc7d` |
| Compressed trace | `4452c157a75ef663334aa5dd1e651eabc59bd9e2b9f80870dd5707f186360cd4` |

Windows Release passed all 24 guest-only CTest entries including the
optional long test with generated WAD. Discovery ran 361 Python tests
with 28 optional skips. The separate long test passed in 243.36 s.
Both board translation units also passed the warning-enabled syntax check.

```powershell
clang++ -std=gnu++20 -Wall -Wextra -Wpedantic -Wno-unused-parameter -Isrc -isystem third_party/moira -fsyntax-only src/board_resolver.cpp src/custom_board.cpp
```

No ledger promotions. These are script-driven captures. Audio review of
the game WAV revealed a prominent gate hit and a much quieter music bed.
Balancing effects against the score, playback from a physical console,
full game logic and real-time performance remain open.

## 2026-12-14 v7 score and interactive gate

Lock `62768bfca2d17bb9a0e51f3a713b553d995a5b5369d8ad778796b0eeaf911ddf`
uses catalog v6. Two new board mailboxes and eight address windows bring
the board to 253 entries including 39 board services. There are 220
registered backends, 33 missing and zero new gameplay ledger claims.
The [score guide](idea0002-music.md) reproduces the following checks.

* Windows Release BootHush SHA-256 `5746c646f36b87f4bbf3a2bd365239d1e42331fbb3a7a54c52ad920b19634a45`.
* V7 preview images manifest SHA-256 `ac465f6934181726b7efba04a39402981cd1972616cc07ee69efd0ab8fafb508`.
  Preview 68000 image SHA-256 `c6ee861a26d7663460569923c95b23afffb454819ca02403890cf3dad05df8cf`.
* Seven guest CPUs completed 43,994,379 instructions and 4,831 trace
  events in 14,062,500 guest microseconds. All 36 stems contributed.
  The SPC700 handled 85 commands, echoed 85 replies and keyed 43 notes.
  The preview mix peaked at 23,030 over 620,156 samples, with no dropped
  trace records, clipping, extra padding or missing samples. WAV SHA-256
  `735b902ef2e90cddc94b8db408c764224746112037f13880eea59060730468d1`.
  A cold replay matched. All 36 individual mutes changed the mix, with
  identical remaining stems and trace. The v6 direct version separately
  passed its own replay and 36 mutes.
* In 430 ms of Sluice, 35 CPUs ran, ten video frames were captured
  and all 36 sources sounded in the open-gate case. The open replay
  matched byte for byte, including the run manifest. A one-bit visibility
  change switched 0x93 to 0x91 and suppressed the gate and score restart.
  Open and closed mixes peaked at 13,411 and 4,291. Neither trace dropped
  events. Changing the visibility bit changes effects as well as music.
  The tests inspect independent score parts and the restart flag.

The Windows Release guest-only suite passed 23/23 CTest entries, including
355 Python tests with 28 optional skips. The rendered preview received
an audio review through the model. No
physical listening, hardware fidelity or full game qualification is claimed.
The current capture capacity for the whole ensemble is 15 seconds.
Unresolved items include the remaining inventory in the v6 source notes,
speech and peripheral audio, authentic device synthesis, further engine
code and the 33 secondary video backends.

## 2026-12-14 v6 cartridge and sound bus qualification

The first v6 lock is `291330abeb89623265c665840eccec80205a39f7216755d3e6a8132d3306c60d`.
It preserves every v5 address window. Of 251 entries, 218 have a registered
backend and 33 lack one. The ledger starts with no gameplay claims. The 30
additions comprise six cartridge interfaces, two sound sources, thirteen
direct storage banks, eight cartridge backing stores and one board input.
The 37 audio entries include 36 sources and the mixer. This is a subset of
the proposed inventory. For chip identity and deferred items see
[source notes](idea0002-v6-sources.md), [DSP-2](idea0002-dsp2.md) and
[MBC7](idea0002-mbc7.md).

The three-CPU diagnostic exercised thirteen individual RAM changes and
propagated an X/Y input change through MBC7, MMC3, OBC1, DSP-2 and S-RTC.
Replay matched and both new sound mutes changed the mix. The baseline had
91 retained trace entries and zero dropped. MBC3 was tested on a separate
LR35902 guest. Separate tests exercised all 36 register ports and releases.
No cartridge battery, optical drive, full decoder, firmware or physical
sensor behavior is implied by a RAM aperture. MMC3 IRQ delivery still needs
a PPU fetch stream and CPU line. The 26 unresolved memory layouts include
new banks whose logical size is known without a confirmed package count.

The [ST018 worker](../ports/quake-idea0002/ST018-PVS.md) runs compiled
visibility code. In the 33-master Sluice test a one-bit row change alters
the ARM acknowledgement from 0x93 to 0x91, blocks the gate and changes the
captured SH-4 layer. The scene, row and interaction are diagnostic. Full
engine execution, arbitrary map loading and Gate F remain open.

Windows Release guest-only regression passed 23/23 CTest entries, 342
Python tests including 28 optional skips. V6 generation was compared to
the checked-in files. Reproduce with the [operator guide](idea0002-operator-guide.md).

## 2026-12-14 audit of 64a84d2

The v1 through v5 locks and original tests remain unchanged. The checked-in v5
ledger contains 188 rows marked implemented and 33 unimplemented. These are
backend registrations. It contains **zero game_proven rows**. The earlier
157 figure below has no reproducible per-instance causal ledger here. Only
the v1 driver currently produces a checked Sluice participation ledger.

The audit added instruction, flag, delay-slot and fault probes for the ARM,
MIPS, SH and smaller cores, MMIO split-write and alias tests, strict memory
and evidence bounds, exact frame scheduling, audio wait accounting and mute
controls. Updated guest builders obtain their WAD from the requested path or
the sibling ClasSICK-Assets tree. No engine executable or artwork is bundled.
The first regression detected 12 clipped samples in v3 and 11 in v5 after
timing changes. Five or more extra stems now select fixed half master gain,
independent of mutes. Raw stems and pre-clamp statistics remain available.

Windows LLVM-MinGW Release passed 23/23 guest-only CTest entries including
307 Python cases (28 optional skips). Commands are in the
[operator guide](idea0002-operator-guide.md). Linux Make targets were
dry-run only. WSL denied access. Native Linux execution remains unverified.
The historical host reference tests were excluded from this qualification.

The legacy CP1610 guest and core still rely on project-specific branch and
compare encodings. The TLCS, 65C816 and other CPU backends implement subsets.
Some math, decompression, video and sound devices are reduced models.
Register activity alone cannot establish hardware fidelity or a playable port.

## Historical handoff claims through v5

- **Gate A (Inventory and lock)**: PASSED
  - `boards/idea0002-full-v1.lock.json` preserved untouched per DEC-0002 (26 donors, 166 instances, SHA-256 `20dbc5d44fc59fcf8d2c3e05024cebdb939fa7b1f751b1b3b51e0c708ce24a2c`, 18/18 conformance fixtures).
  - `boards/idea0002-full-v2.lock.json` preserved untouched (170 instances, SHA-256 `6f4553321750bad3241bb144528e5e348fd3e9aee85c19c2b5462994d5470185`, 88/170 implemented).
  - `boards/idea0002-full-v3.lock.json` preserved untouched (177 instances, SHA-256 `a6d58c583a54a55a0f4b775a93d131d92064a53251a39b13e388b2695525f611`, 123/177 implemented).
  - `boards/idea0002-full-v4.lock.json` preserved untouched (194 instances, SHA-256 `f4b09caf31ef6c9056437ea6089cd8adb34f380d25055b42739dfd0221914f5e`, 161/194 implemented).
  - Explicit successor `boards/idea0002-full-v5.lock.json` resolved & validated (26 donors + **24 authentic cartridge add-on chips & expansion RAM modules**, **221 instances**, SHA-256 `1d2d2aa58494b81e594bbf06f561f23703b209284036e05b47ab483b5940f9b6`, **188 / 221 implemented [85.1%]**: **37 / 40 CPUs**, **35 / 35 [100%] audio blocks**, **72 / 72 [100%] memory devices**, **41 / 42 helpers**, `33` remaining unimplemented secondary video/GPU chips).
- **Gate B (Hardware execution)**: PASSED — **33 live CPUs across ALL 26 / 26 donor consoles + 3 programmable cartridge add-on CPUs** (`snes.addon_superfx` GSU-2 RISC, `snes.addon_sa1` 10.74 MHz 65C816, `snes.addon_st018` 21.48 MHz ARMv3) + **5 hardware cartridge math/geometry/decompression coprocessors** (`genesis.addon_svp`, `snes.addon_dsp1`, `snes.addon_cx4`, `snes.addon_sdd1`, `snes.addon_spc7110`) executing real native machine code & hardware math in exact `__uint128_t` rational lockstep over modeled buses, wait states, hardware reset control, bridges/mailboxes, and negative fault checks.
- **Gate C (First Quake code)**: PASSED — Host C reference (`quake_pvs_reference`), ClasSICK `WAD2` loader (`quake_wad_loader`), and live 68000 guest `Quake_DecompressVis_Checked` + `Quake_R_MarkLeaves` pass all exact vectors, malformed-row guards, visframe reuse, A→B→A roundtrip, and 1-bit controlled PVS change.
- **Gate D (Audiovisual multi-chip execution — expanded to ALL 26 CONSOLES + CARTRIDGE ADD-ON BAY: 33 CPUs / 34 Sound Chips / 3 Video Layers / 5 Hardware Coprocessors)**: PASSED
  - `idea0002-full-v1` (`tests/test_idea0002_quake_sluice.py`): 3-CPU / 2-sound-chip *Sluice v1* (`22 / 166` `game_proven`).
  - `idea0002-full-v2` (`tests/test_idea0002_v2_multichip.py`): 6-CPU / 5-sound-chip / 3-video-layer 3D ClasSICK *Sluice v2* (`36 / 170` `game_proven`).
  - `idea0002-full-v3` (`tests/test_idea0002_v3_thirteen_cpu.py` + animated MP4 demo `scripts/render_sluice_v3_video.py`): 13-CPU / 10-sound-chip / 3-video-layer *Sluice v3* (`62 / 177` `game_proven`).
  - `idea0002-full-v4` (`tests/test_idea0002_v4_all26_consoles.py`): ALL 26 consoles (30 CPUs / 27 Sound Chips / 3 Video Layers, `130 / 194` `game_proven`).
  - `idea0002-full-v5` (`tests/test_idea0002_v5_addons.py`): **ALL 26 CONSOLES + 24 CARTRIDGE ADD-ON CHIPS & EXPANSION RAM MODULES (33 CPUs / 34 / 34 Hardware Sound Chips / 5 Hardware Coprocessors / 3 Video Layers)** live together:
    - **Programmable Cartridge CPUs**: **SNES Super FX GSU-2** (real `MULT` `7×9=63` + 16 `PLOT` pixels into 64 KiB `snes.superfx_ram_64k`, ack `0x91`), **SNES SA-1** (`'SA1!'` in 2 KiB I-RAM, ack `0x92`), **SNES SETA ST018 ARMv3** (`'ST18'` in 16 KiB SRAM, ack `0x93`).
    - **Hardware Math/Geometry/Decompression Coprocessors** (verified live into 128 KiB `genesis.svp_dram_128k`): **Sega SVP SSP1601** (3D rotation `(100,0)@45° → (70,70)`), **SNES NEC DSP-1** (`sin(90°)=32767, cos(90°)=0`), **SNES Capcom Cx4** (`sqrt(30²+40²)=50`), **SNES S-DD1** (`0x1234 → 0x13175234`), **SNES Sharp SPC7110** (`120×30=3600`, `120÷30=4`).
    - **ALL 34 / 34 hardware sound generators** (all 27 v4 console chips + **Konami VRC6**, **Konami VRC7 YM2413 OPLL**, **Sunsoft 5B YM2149F**, **Namco 163 Wavetable**, **Nintendo MMC5**, **Atari 2600 Pitfall II DPC 3-ch**, **Master System YM2413 FM Sound Unit**) producing audible non-clipping 44.1 kHz stems (`clip == 0`) with cold-boot byte-exact replay and individual causal `--mute-audio` falsification proofs!
    - **ALL 6 Expansion RAM Cartridges** live & verified: `genesis.svp_dram_128k` (128 KiB), `nes.mmc5_exram_1k` (1 KiB `'MMC5'`), `atari2600.addon_sara_ram_128b` (128 B `'SARA'`), `n64.addon_expansion_rdram_4m` (4 MiB `'EXPK'`), `saturn.addon_ram_cart_4m` (4 MiB `'4MB!'`), `pce.addon_arcade_ram_2m` (2 MiB `'AC2M'`).
    - Verified coverage on `idea0002-full-v5`: **157 / 221 `game_proven`** (`full_release_qualified: false` while `33` secondary GPU/VDP chips remain unimplemented).
- **Gate E (Full playable Quake C engine)**: IN PROGRESS — SH-4 core, hardware reset release, `Sys_FloatTime` (TMU0), live WAD2 parser, and live double-buffered 3D textured Sluice renderer are running; remaining work is cross-compiling full upstream WinQuake C (`host.c`, `pr_exec.c`, `sv_phys.c`, full BSP loader) with an SH-4 C cross-compiler onto `dreamcast.main_ram_16m`.
- **Gate F (Full-board qualification)**: NOT YET REACHED — `157 / 221` instances `game_proven` on `idea0002-full-v5`; remaining unimplemented instances are strictly the **33 secondary display/GPU/coprocessor chips** (21 video chips, 8 GPUs, 3 GPU coprocessors, 1 Saturn SCU).

## Hardware Bugs Exposed & Fixed by Guest Workloads

1. **Genesis VDP 32-bit `MOVE.L` port mirror bug** (`src/custom_board.cpp`): Added authentic `+2`/`+6` port mirroring for Moira split 32-bit writes.
2. **SH-4 hardware reset gating & multi-MHz standby stepping** (`src/custom_board.cpp`, `src/board_sh4.h`, `src/board_mips.h`, `src/board_arm.h`): Added clock sync on `board.sh4_reset_ctrl` release and authentic `SLEEP` / `WAIT` / `SWI` standby stepping.
3. **CP1610 16-bit word-aligned AY-3-8914 register decode** (`src/custom_board.cpp`): Mapped 16-bit word offsets `(addr - base) >> 1` cleanly to AY-3-8914 registers `0..15`.

## Next Concrete Failing Test / Target Milestone

- **Next failing strict check**: `--machine custom --board boards/idea0002-full-v5.lock.json --strict-full` exits `1` (`status: "missing_backend"`) with the remaining `33` secondary display/GPU/coprocessor backends.
- **Next engineering step**: Wire an SH-4 C cross-compiler (`sh4-elf-gcc`) for full upstream WinQuake C bring-up (Gate E), or implement the remaining 33 secondary display/GPU backends toward 100% Gate F qualification.
