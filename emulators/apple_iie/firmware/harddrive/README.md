# ProDOS HDD peripheral firmware

`slot7_hdd.asm` is slot independent. The default slot 7 installation is
configured by `rom_firmware.c`; it is not encoded into the assembled ROM. The
source uses logical `$C000` for IOSEL and the shared physical `$C800` expansion
window. All shared IOMEM addresses and the accepted HDD v1 wire protocol remain
fixed.

## Runtime slot context

Both the `$Cn00` boot entry and independently callable `$Cn80` driver entry
detect their executing slot before entering `$C800`. They use Apple's `$FF58`
RTS stack technique: `JSR $FF58; TSX; LDA $0100,X`. The high byte of the just
returned-to IOSEL address is checked as `$C1` through `$C7`; the low nibble is
raw slot `n`. Four shifts derive `n0` for the ProDOS unit and I/O conventions.
The raw `n` is passed transiently in `$3F`, while `$3A`–`$3E` remain call-local
scratch. Interrupts are masked during stack inspection. Calls must execute this
sequence from the selected slot's IOSEL page with the normal 65C02 stack.

The boot entry supplies `n0` in both ProDOS unit `$43` and X at the `$0801`
transfer. The driver validates the requested unit's slot bits against the
detected `n0`, returns STATUS block count in X/Y, preserves required READ/WRITE
registers, calls the shared `$C800` code, and releases expansion selection via
`$CFFF` before returning to the caller.

## Persistent transport state

Each installation owns a two-byte state in the canonical MAIN bank of the
page-one screen holes:

| Address | Slot-relative base | Clear value | Locked value |
| --- | --- | --- | --- |
| low byte | `$0478+n` | `$00` | `$A5` |
| high byte | `$04F8+n` | `$FF` | `$5A` |

Only the exact `$00/$FF` pair permits a request. A fault, partial update, or
unknown pair fails closed. Setting the lock writes the low byte first; a fully
consumed response clears the low byte before writing the high clear signature,
so interruption leaves an invalid locked pair. No state is stored in ProDOS
zero-page scratch. The slot-relative index is always raw `n`, not `n0`.

State accesses save the caller's 80STORE, RAMRD, RAMWRT and PAGE2 settings,
force MAIN/PAGE1 only while reading or writing the screen holes, and restore
those settings and processor flags before returning. This preserves the
screen-hole ownership boundary across supported memory mappings. Normal screen
output leaves the bytes alone, but system software that deliberately clears or
copies the whole page can overwrite them; initialize the state again after
such an operation.

## Startup and coordinated recovery

On a normal Apple IIe power-on, the Autostart ROM marks its cold-start path
with the `$E000/$45` reset-vector signature and probes slot 7 downwards. The
card's `$Cn07=$3C` signature makes that scan recognize the boot ROM. At its
first cold-start entry, the firmware initializes only this card's MAIN
screen-hole pair to `$00/$FF`; the default slot 7 uses `$047F/$04FF`, and slot
4 uses `$047C/$04FC`. The identical assembled ROM can therefore boot from a
supported slot without monitor setup. Ordinary warm `PR#n`/`Cn00` entries do
not initialize this state and preserve a fault lock. Once the cold scan has
been handled, firmware advances the reset vector to Apple's standard
`$E003` Applesoft warm entry; ProDOS can replace it with its own handler later.
This consumes the cold-start marker even if a fault stops the initial boot.

With the current `hdd_01.bin`, a cold boot reads block 0 and starts the disk's
ProDOS startup selector, showing the `/HDD/` volume and its configured
applications. Reaching that selector through the Apple reset path is the HDD
boot result; which application the selector starts is determined by the disk
image.

A mailbox reset or ordinary warm entry does not establish a new HDD transport
session. A partial or uncertain exchange remains fail-closed until the Apple,
CPLD, SPI path and HDD device have been coordinated through a full power-off
and fresh power-up. The normal cold-start path then initializes the latch as
part of boot. If recovery must retain RAM or avoid another cold boot, use the
Apple monitor with 80STORE off, RAMRD/RAMWRT set to MAIN, and PAGE1 selected;
for slot `n`, write `$00` to `$0478+n`, then `$FF` to `$04F8+n`, with the high
clear signature last. Do not clear the latch after a warm restart or while any
transport participant may still retain a partial transaction.

The two-byte signature makes arbitrary stale values fail closed. Whole-page
software overwrites can erase the token and require explicit reinitialization
before the next HDD request. The accepted IOMEM interface has no hardware reset
handshake, so the coordinated full restart remains necessary after an
uncertain exchange even though a normal fresh power-on no longer needs monitor
intervention.

This lifecycle and shared-IOMEM ownership constraint apply to future
peripherals; their state allocation and protocol remain separate work.
