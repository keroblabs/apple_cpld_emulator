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

## Coordinated recovery

A mailbox reset or ordinary `PR#n`/`Cn00` entry does not establish a new HDD
transport session and never clears the state. A partial or uncertain exchange
requires a coordinated full power-off of the Apple computer, CPLD, SPI path and
HDD device, followed by a fresh power-up. After that reset, use the Apple
monitor with 80STORE off, RAMRD/RAMWRT set to MAIN, and PAGE1 selected. For a
card in slot `n`, write `$00` to `$0478+n`, then `$FF` to `$04F8+n`; the high
clear signature must be written last. For the default slot 7 these are
`$047F` and `$04FF`; for slot 4 they are `$047C` and `$04FC`. Then boot with
`PR#n` or enter the card's `$Cn00` page. Do not perform the clear after a warm
restart or while any transport participant may still retain a partial
transaction.

The two-byte signature makes arbitrary stale values fail closed. As with any
RAM-resident initialization token, an uninitialized RAM pair that happens to
equal `$00/$FF` is indistinguishable from an operator initialization; the
firmware has no hardware reset handshake in the accepted IOMEM interface.
The coordinated power-off and explicit monitor initialization are therefore
part of the recovery procedure. Whole-page software overwrites can also erase
the token and require operator initialization before the next HDD request.

This lifecycle and shared-IOMEM ownership constraint apply to future
peripherals; their state allocation and protocol remain separate work.
