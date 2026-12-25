# V22 motion decoder, more buttons and motors

[All chips v22](../boards/all-chips-v22.bhm) pins
`4b274cd683658d56634589592aac0e0f3cc742a952986799a9cfce6751e07b5b`.
The [generator](../scripts/generate_idea0002_v22.py) verifies the frozen v21
inputs and keeps their 255 entries with all of their wiring. It adds two
parts, `ps1.mdec` and `ps1.dma`, so that a guest can play movies the way the
PlayStation did. It also gives the ARM60 four more buttons and the motors of
a gamepad. V21 images still select the v21 lock. Rebuild images to opt into
v22.

## Path of a movie

1. The [media drive](media-drive.md) or the ARM60 puts packed pictures into
   `ps1.main_ram_2m`. The ARM60 sees these 2 MiB at `0x1c000000`,
   `guest_abi.arm60_ps1_ram_base`, in units of 1, 2 or 4 bytes.
2. The R3000A turns them into run-level codes. DMA channel 0 hands the codes
   to the motion decoder, and channel 1 brings the pixels back.
3. DMA channel 2 sends the pixels to the PS1's GPU, which shows them as a
   picture of 320×240 in 24-bit color.

All addresses are those of the console, as the R3000A sees them:

| Address | `guest_abi` | Device |
| --- | --- | --- |
| `0x1f801080` | `ps1_dma_base` | DMA channels 0 to 2, 16 bytes apart |
| `0x1f8010f0`, `0x1f8010f4` | | DMA control and interrupt flags |
| `0x1f801810`, `0x1f801814` | `ps1_gpu_local_base` | GP0 and GP1 |
| `0x1f801820`, `0x1f801824` | `ps1_mdec_base` | Motion decoder |

Every register takes whole words only. The ARM60 and the ST018 keep their
own port to the same GPU.

## Motion decoder

A word at `0x1f801820` is a command or one of its parameters. Reading there
faults, because pictures leave through DMA channel 1. `0x1f801824` takes the
control word: bit 31 resets, bit 30 asks channel 0 for input, bit 29 offers
output to channel 1. A read gives the status with the documented layout.

| Command, bits 31:29 | Other bits | Parameters |
| --- | --- | --- |
| 1, decode | 28:27 select 4-bit gray, 8-bit gray, 24-bit or 15-bit color. 26 makes the output signed, and 25 is bit 15 of 15-bit color | As many words as bits 15:0 say |
| 2, quantization table | 0 adds the table for color | 16 or 32 words, 64 bytes each |
| 3, transform | | 32 words, 64 signed halfwords |

Codes are halfwords, the low one of a word first. A block starts with the
quantizer step in bits 15:10 and its signed first value in bits 9:0. Then
each code skips as many places as bits 15:10 say and sets the next one to
its signed level. `0xfe00` ends the block. A step of 0 leaves out the table
and the diagonal order. Six blocks make a color square of 16×16 pixels: red
difference, blue difference, then four blocks of brightness. One block makes
a gray square of 8×8.

A color square leaves in rows, red first, with 192 words in 24-bit color and
128 in 15-bit color. If channel 2 uploads a column of squares, each 24
halfwords wide, it needs no copy in between.

The decoder finishes 9,000 color squares a second, the maximum that Sony's
*Run-Time Library Overview 4.7* gives in its chapter on compressed pictures.
That is 31.1 ms for a picture of 320×224. Gray blocks take a sixth of that
time. The speed does not depend on the codes. One finished square waits in
the decoder, and the next one starts when it has left.

## DMA channels

Each channel has its address, its count (words of a block in bits 15:0,
blocks in 31:16) and its control word. `0x1f8010f0` holds the enable bits 3, 7
and 11, which are off after a reset.

| Channel | Control word | Words in a block |
| --- | --- | --- |
| 0, to the decoder | `0x01000201` | 1 to 32 |
| 1, from the decoder | `0x01000200` | 1 to 32 |
| 2, to the GPU | `0x01000201`, after GP1 `0x04000002` | 1 to 16 |

The start bit 24 clears itself at the end. Channel 2 takes 17 clocks of
33.8688 MHz for 16 words and delivers them at its end. A processor polls the
control words, because interrupts do not reach the R3000A.

## Pictures in 24-bit color

GP1 `0x08000011` shows 320×240 pixels of three bytes each. A row takes 480
halfwords of the VRAM and starts at the origin of GP1(05h). The board
enlarges the picture to 640×480. Each new pixel takes 9/16 of the nearest old
one, 3/16 of its neighbor in the row and in the column, and 1/16 of the one
across.

Such a picture is opaque. It covers the PVR2's color buffer and the VDP2
plane. The layers that the board draws in front of the PS1 GPU stay there:
the tile accelerator's, VDP1's and the 32X's overlays and the two insets. Hide
them for a full-screen movie. A publication still needs the PVR2's scanout.

## Limits

The arithmetic follows the published description of the decoder. Unknown on
the real chip, and therefore not claimed: how it rounds products, negative
quantized values and colors, and how long tables take to load. The board has
these further limits:

- Transfers leave the processor alone, although they take the console's bus.
- Channels work by request of the device and forward. Chopping, linked lists,
  a manual start, other channels and interrupts fault.
- Status bit 30 shows a full input only.
- Codes before the tables, and a command that ends inside a square, fault with
  a reason instead of decoding garbage.

`devices["ps1.mdec"]` in the run report counts commands, blocks, squares and
words. `devices["ps1.dma"]` counts the transfers and words of each channel.
The trace holds one `dma_control` entry for each write to a control word.

## Four more buttons

The ARM60 finds them in its button word at `0x05000000`.
`guest_abi.play_more_mask` is `0x3c00`. The names say what the desktop
player calls them, and a guest is free to use them for something else.

| Bit | Name | Keyboard | Gamepad |
| --- | --- | --- | --- |
| 1024 | Hand brake | Shift | X |
| 2048 | Look back | B | Y |
| 4096 | Camera | C | Right stick pressed |
| 8192 | Display | Q | Left stick pressed |

Replays and library hosts set them like the other buttons. Older boards
refuse these bits.

## Motors of a gamepad

The ARM60 writes one word at `0x05000010`, `guest_abi.arm60_play_motors`. Bits
7:0 drive the heavy motor and bits 15:8 the light one, each from 0 to 255. Any
higher bit faults. A quarter of a second of guest time after the last write
both motors rest, so a guest writes again for as long as it wants them.

The window passes the word on to XInput with `--gamepad`. The motors also stop
when the window loses the focus or closes. Library hosts read the word with
`bh_board_get_motors`. A run report says in `input_accounting.motors` what they
do at its end, and in `motor_writes` how often the guest wrote. No person has
felt the motors yet: the tests stop at the call to XInput.

Run `python -B tests/test_mdec.py` and `python -B tests/test_play_pad.py` with
`BOOTHUSH_EXE` set, and the native tests `board_mdec` and, on Windows,
`board_look_controls`.
