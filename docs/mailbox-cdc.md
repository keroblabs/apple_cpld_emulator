# CLK_14M SPI, mailbox and paddle timing

## Clock ownership

`CLK_14M` is the only functional clock for the SPI receiver, SPI transmitter,
controller payload staging, IOMEM capture, mailbox state and paddle timer. The
physical `spi_cs`, `spi_clk` and `spi_mosi` pins are asynchronous inputs. Each
passes through a two-register synchronizer; framing and MOSI decisions use only
stage two. Edge history and a three-cycle settling guard prevent reset values
from being interpreted as a frame. SCLK is never used as a register clock.

Generated `PHI_0` is a phase enable for CPU-facing behavior, not a register
clock. Its sampled rise is recognized one `CLK_14M` edge into the high phase:
IOMEM captures read data and write payload there, and CPU mailbox requests are
latched from the stable bus. On the sampled fall, one master edge into the low
phase, the request toggle commits and the CPU-visible pending state snapshots
the controller toggle. Pending status therefore stays fixed through the CPU
high-phase read aperture. Request payloads stay unchanged while pending. RX
and keyboard payloads are written only when their one-entry mailbox is empty;
a full mailbox rejects the next write without replacing the held byte.
Selector 0 consumes only the outgoing byte advertised in that frame's status
snapshot, and clears that exact request once.

## SPI wire and timing contract

The existing controller protocol remains in use:

1. Keep CS high and send five rising SCLK edges before each frame. End with
   SCLK low. These clocks let the request synchronizer settle and refresh the
   status shifter.
2. Assert CS with SCLK low and allow at least three `CLK_14M` rising edges of
   setup before the first SCLK rise.
3. Send five selector/status bits followed by eight payload bits (13 rising
   edges). The optional fourteenth trailing edge is accepted; further edges
   saturate without replaying a command.
4. Keep CS low until SCLK has returned low and for at least three more
   `CLK_14M` rising edges. The next frame begins with the five-clock preamble.

The receiver uses the synchronized SCLK rising edge to shift MOSI and advance
MISO. MISO can change up to three `CLK_14M` rising edges after the physical
SCLK rise. The master samples MISO during the low phase before the next rise;
with the minimum high/low times below, MISO has settled before that sample.

| Signal condition | Minimum | Qualification basis |
| --- | ---: | --- |
| SCLK high phase | 3 `CLK_14M` rising edges | Ensures high is sampled by the two-stage synchronizer and leaves MISO stable before low-phase sampling |
| SCLK low phase | 3 `CLK_14M` rising edges | Ensures low is sampled and provides MOSI setup before the next rising edge |
| CS setup before first SCLK rise | 3 `CLK_14M` rising edges | Allows synchronized CS to open the frame before the first data edge |
| CS hold after final SCLK falling edge | 3 `CLK_14M` rising edges | Lets the final synchronized SCLK edge complete before frame cancellation |
| MOSI setup and hold around every SCLK rise | 3 `CLK_14M` rising edges each | Gives the MOSI synchronizer a stable value at the receiver's edge decision |
| MISO update latency | At most 3 `CLK_14M` rising edges after SCLK rise | Two input stages plus synchronized edge detection |

At the nominal 14.318180 MHz oscillator, the minimum six-clock bit period is
about 419.0 ns, or a **2.386 MHz maximum supported SCLK**. The emulator's
current master uses 6- or 7-`CLK_14M` half-periods (about 1.15 MHz average),
within this limit. Directed simulation covered the six-clock minimum period
and all 70 integer-nanosecond phase offsets across the nominal 69.841279 ns
oscillator period. Faster clocks,
real board setup/hold, pin delay, metastability MTBF and package placement are
not qualified. The SDC does not create an SCLK clock; its only asynchronous
exceptions end at the three first-stage SPI input registers. All subsequent
logic remains timed by `CLK_14M` or related `PHI_0`.

Status continues to describe the last CS-high snapshot. Poll before consuming
Apple-to-controller data and keep polling until pending clears before sending
another byte/key. Selectors remain: 0 consume Apple byte, 1 post controller
byte, 2 post keyboard code, 3/4/6/7 set paddles, 5 status-only poll, and 8 set
buttons. Reset invalidates in-flight frames. After reset, wait for synchronized
CS-high/SCLK-low idle before starting another frame; SCLK may remain stopped
high or low throughout reset because reset release and functional reset
progress on `CLK_14M`.

## Paddle measurement and snapshots

The paddle block is also clocked only by `CLK_14M`. It accepts a qualified
C070/C073 strobe at a generated `PHI_0` rising phase, asserts all four paddle
outputs, and snapshots the four published controller values on that trigger.
Updates received during a measurement publish during CPU low phase and affect
the next trigger only. A trigger held through release does not retrigger; the
block returns to idle only after the shared counter reaches 255 and the strobe
is inactive.

The old divider advanced once per `PHI_0` rising edge and counted 0 through 12,
so one counter increment is 13 CPU periods. Since one CPU period is 14 master
clock cycles, the equivalent oscillator interval is 182 `CLK_14M` rising
edges. The divider terminal is therefore 181 (counts 0 through 181), not 182.
The output comparison occurs on the sampled `PHI_0` rising phase: value zero
drops on the first compare, and value *n* has a measured pulse width of
`(13*n + 1) * 14` oscillator rising edges. The 255 setting is 46,424 edges.

Directed tests checked widths 0, 1, 70, 90, 128, 200, 254 and 255, reset
defaults 128/200/70/90, simultaneous selector-3 completion and paddle trigger,
old-snapshot retention during that collision, next-run adoption of the new
value, and no retrigger with a held strobe. The mailbox bench also checks
selector-8 button updates, CPU-visible pending timing, backpressure, optional
trailing/overflow clocks, CS abort, 70 integer-nanosecond asynchronous phase
offsets for selector 0, and reset with SCLK stopped both high and low.

## Constraints and remaining board work

`quartus/maxii/cpld_top.sdc` constrains the nominal oscillator and generated
CPU clock. It false-paths only the three asynchronous input-pin to first-stage
synchronizer arcs; no broad asynchronous clock groups, SCLK clock, bundled-data
exception, or fabricated pin delays are used. Internal synchronized paths are
kept visible to TimeQuest. The IOMEM read mux is combinational behind the
top-level PH3 output gate, so read ownership starts one master period after
PHI2_O rises. The Verilator scheduler captures the selected read value once
PH3 is active. IOMEM write payloads capture at +2 master periods; mailbox
request intent is sampled at +1 master period. SRAM writes remain qualified
only by the undelayed PHI2 high phase.
Actual package pin locations and board input/output timing are absent, so
fitting and TimeQuest results remain engineering data, not board timing
sign-off. Reset assertion/release on the physical board, external controller
timing, synchronizer placement/MTBF and oscillator accuracy still require
hardware-specific qualification.
