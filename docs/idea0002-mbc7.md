# IDEA-0002 v6 MBC7 cartridge

The 68000 accesses `gameboy.addon_mbc7` through byte transactions at
`$470000–$47FFFF`. Add `$470000` to the cartridge addresses below. This is a
board bridge to a Game Boy cartridge interface. The ROM bytes are data to the
68000 guest. This path does not boot a retail game.

## Hardware basis

The [DMG-A40-01 board record](https://gbhwdb.gekkio.fi/cartridges/CGB-KTNE-0/endrift-1.html)
identifies a ROHM MBC7, an OKI 8 Mbit mask ROM, an LC56 EEPROM and an Analog
Devices ADXL202JQC. [Endrift's hardware notes](https://gbdev.gg8.se/forums/viewtopic.php?id=448)
and the [older GBDev register description](https://gbdev.gg8.se/wiki/articles/MBC7)
give the two enable writes, register aliases, sample sequence and serial pins.
The EEPROM follows the x16 Microwire protocol in
[Microchip DS20001794J, table 1-3 and sections 2.4–2.9](https://ww1.microchip.com/downloads/aemDocuments/documents/MPD/ProductDocuments/DataSheets/93AA56X-93LC56X-93C56X-2-Kbit-Microwire-Compatible-Serial-EEPROM-Data-Sheet.pdf#page=5).
The LC56 marking alone does not prove a specific die revision. These references
support a functional model. We have no physical cartridge measurements of our own.

## Mapping and input

| Address | Read | Write |
|---|---|---|
| `$0000–$1FFF` | Fixed ROM bank 0 | First gate opens for `$0A` |
| `$2000–$3FFF` | Fixed ROM bank 0 | Select a 16 KiB ROM bank |
| `$4000–$5FFF` | Selected ROM bank | Second gate opens for `$40` |
| `$6000–$7FFF` | Selected ROM bank | Ignored |
| `$Ax0x` | `$FF` | `$55` clears both samples to `$8000` and arms a latch |
| `$Ax1x` | `$FF` | `$AA` while armed snapshots X and Y and disarms |
| `$Ax2x–$Ax5x` | X low, X high, Y low, Y high | Ignored |
| `$Ax6x` | `$00` | Ignored |
| `$Ax8x` | Serial pin levels | Set CS, CLK and DI |

Both gates must be open for `$Axxx`. Only address bits 4–7 select a
register within this region. Other reads return `$FF` and other writes are
ignored. The model uses exact gate values and any other value closes that
gate. It selects ROM bank 1 at reset. Six bank bits address the 1 MiB
`gameboy.mbc7_rom_1m` image and a zero selection maps bank 0. Gate behavior
outside the usual enable sequence and the zero alias remain provisional.

`board.mbc7_tilt_input` is a four-byte **synthetic input**, separate from the
cartridge ROM and EEPROM. The default `D0 81 D0 81` approximates a centered
sample. Add `--overlay board.mbc7_tilt_input:0:37816582` to a v6 run with a
guest that performs the latch sequence. The guest should read X = `$8137`
and Y = `$8265`. A subsequent clear must expose `$8000` on both axes until
the next latch. The fixture specifies raw counts. It neither samples a host
sensor nor models acceleration, pulse widths, calibration, noise or motion
over time.

## EEPROM

At `$A080`, bit 7 drives CS, bit 6 drives CLK, bit 1 drives DI and bit 0
reports DO. Start with CS low. Assert CS and present DI before each positive
clock edge. Shift one start bit of 1, then the ten bits below, MSB first.
Leading zeroes before the start bit are ignored. Keep CS asserted through
the data phase. Lower CS to finish. In this table `a` denotes a word address
bit and `x` is ignored.

| Operation | Ten bits after start | Data phase |
|---|---|---|
| READ | `10xaaaaaaa` | Dummy zero on the last address edge, then 16 bits out, MSB first |
| EWEN | `0011xxxxxx` | Enable writes and erases |
| EWDS | `0000xxxxxx` | Disable writes and erases |
| WRITE | `01xaaaaaaa` | 16 bits in |
| ERASE | `11xaaaaaaa` | Set one word to `$FFFF` |
| WRAL | `0001xxxxxx` | 16 bits in, fill every word |
| ERAL | `0010xxxxxx` | Set all words to `$FFFF` |

Continue clocking a READ to advance through the 128 words, wrapping to
word 0. Reads of the pin register alone never advance the stream. Writes
are initially disabled. Only a complete transaction with falling CS can
commit a change. Closing either gate discards an in-progress command.
The model assumes an idle DO pull-up, immediate completion and sufficient
programming voltage. Electrical timing, busy intervals, endurance and
cross-run persistence are outside this model.

`gameboy.mbc7_eeprom_256b` starts erased unless preloaded or overlaid.
The board stores a word's high byte first. After enabling writes, writing
`$3579` to word 3 and disabling writes, a serial read of word 3 must return
`$3579` even after an attempted erase. Independently check the backing
bytes with `--inspect-bank gameboy.mbc7_eeprom_256b:6:2` and expect `3579`.

In `devices["gameboy.addon_mbc7"]`, `latches` counts successful snapshots.
`pin_reads` and `pin_writes` count raw register traffic. `eeprom_reads`
counts complete words clocked out and `eeprom_writes` counts committed
program or erase commands, including one per bulk command.
`protected_writes` counts write-disabled attempts. `aborted` counts
incomplete command or write payloads and commands discarded by gate closure.
Check guest RAM readback alongside these counters to establish consumption.
