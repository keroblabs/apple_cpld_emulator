# CPLD-HW-0015 verification report

**Result:** implementation and evidence submitted for review. This is not a
board timing or hardware sign-off.

**Source repository:** `apple_cpld_emulator`, branch `maxii-spi-slave`

**Baseline:** `a1d6ce78502a63c1ba5a557fddec516058284032`

**Implementation checkpoint:** `239fced51b9f7c5019242ea8a941d93d26a91b3f`

**Host:** `devel`, Linux `6.18.10-100.fc42.x86_64`

**Tools:** Verilator `5.045 devel`, GCC `15.2.1`, Quartus Prime Lite
`25.1std.0 Build 1129`.

## Change summary

The SPI receiver, transmitter, frame state, reset release, mailbox toggles,
controller payloads and buttons now use only `CLK_14M`. Asynchronous CS, SCLK
and MOSI each pass through two synchronizer registers; edge and data decisions
use stage two. A settling guard and synchronized idle rearm prevent reset-era
pin levels from becoming a frame. Reset completes with SCLK stopped high or
low. The wire protocol remains five CS-high preamble clocks, thirteen frame
clocks, and an optional fourteenth trailing clock; overflow clocks cannot
replay a command.

CPU-facing IOMEM and mailbox state also use `CLK_14M`. A sampled PHI_0 rise
acts as a high-phase enable to capture the write payload and latch CPU request
controls. A sampled PHI_0 fall commits request/acknowledgement state during CPU
low phase, keeping pending status steady throughout the read aperture. The
selected IOMEM read mux remains combinational behind the top-level PHI_0 output
gate so DATA ownership begins at PHIO_0 rise. This retains CPU read timing
without clocking IOMEM registers from PHI_0. The Verilator bus snapshot remains
at the generated PHIO_0 rising phase.

Paddle measurement now uses the oscillator and a PHI_0 phase enable. The
former divider counted 0 through 12 on PHI_0 rises; the equivalent interval is
13 × 14 = 182 oscillator rises, implemented with terminal count 181. A
simultaneous completed SPI paddle update and CPU trigger deterministically
uses the old value for the active measurement and publishes the new value for
the next run. Button bits publish together during CPU low phase. The
owner-accepted LS259 implementation, package pins and firmware were unchanged.

## Verification results

| Command / procedure | Result | Evidence |
| --- | --- | --- |
| `bash tests/test_clock_block.sh` | PASS; /14 ratio, seven rises per half-period, startup low | [`full-regression.log`](logs/full-regression.log) |
| `bash tests/test_mailbox_cdc.sh` | PASS; 162 SPI/mailbox checks, 70 asynchronous phase offsets, minimum supported SCLK, stopped-high and stopped-low reset | [`full-regression.log`](logs/full-regression.log) |
| `bash tests/test_paddle_block.sh` | PASS; 181,788 timing, snapshot, collision and release checks | [`full-regression.log`](logs/full-regression.log) |
| `verilator --lint-only -Wall -Wno-UNUSEDPARAM --pins-inout-enables --top-module cpld_top -Irtl_single rtl_single/*.v` | PASS | [`verilator-lint.log`](logs/verilator-lint.log) |
| `bash emulator/onboard/verification/run_tests.sh` | PASS; exit 0. Rebuilt current RTL with Verilator; both production boots, ROM download, IOMEM/mailbox, HDD/ProDOS, desktop BASIC, keyboard, 40/80-column, external peripheral and Disk II checks passed. The shared-core suite reported 47,116 checks, zero failures. | [`full-regression.log`](logs/full-regression.log) |
| `bash scripts/build-maxii.sh epm570` | PASS; EPM570T100C5 analysis, fit, assembler and TimeQuest completed | [Quartus report directory](quartus/EPM570T100C5_20261206_234952/) |
| Physical-board test, package pin qualification, board I/O timing and metastability MTBF | NOT TESTED; no board pin map or external I/O timing data were provided, and this MAX II device family does not support Quartus' metastability report | — |

The full suite includes deliberate negative and mutation probes. Their
expected rejection messages are present in the log; the suite itself exited
zero. Both original media images remained unchanged:

- HDD: `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`
- Disk II: `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`

## Emulator performance

The final full-regression cold boots completed the real 57,627-byte receive
with poisoned SRAM and 256 bytes of Stage 1. CPU cycle totals match the
HW-0014 submitted run. The oscillator-accurate model evaluates the actual
14.318180 MHz clock in both phases, which increases host wall time.

| Mode | CPU cycles | Bus cycles | Oscillator rises | SPI frames | Wall time |
| --- | ---: | ---: | ---: | ---: | ---: |
| Integrated / ProDOS and HDD | 3,515,951 | 5,568,048 | 77,952,672 | 274,290 | 11.41 s |
| Desktop / BASIC | 3,535,671 | 3,693,496 | 51,708,944 | 180,800 | 11.92 s |

The HW-0014 report measured 6.71 s integrated and 7.13 s desktop on the same
host/toolchain. These HW-0015 runs are about 1.70× and 1.67× slower,
respectively. Desktop bus/frame counts match HW-0014. The integrated run
records 24,576 fewer bus cycles and 1,229 fewer SPI frames than that earlier
checkpoint while reaching the same CPU cycle total and verified boot state;
the full transaction trace was not asserted identical across the CDC change.
These are measured counters, not a performance target.

## SPI timing contract

All minima are specified in `CLK_14M` rising edges at the nominal
14.318180 MHz oscillator (69.841279 ns period). The directed bench checks all
70 integer-nanosecond phase offsets across one oscillator period and tests the
minimum high/low interval.

| Condition | Minimum / bound | Qualification |
| --- | ---: | --- |
| SCLK high phase | 3 oscillator rises | Synchronized rising edge is accepted; the following low phase allows MISO to settle before the master sample |
| SCLK low phase | 3 oscillator rises | Synchronized low level and MOSI setup before the next rising edge |
| CS inactive interval | Five CS-high SCLK rising edges, ending with SCLK low | Existing status-refresh/reset-release preamble |
| CS setup before first SCLK rise | 3 oscillator rises | Synchronized frame-open setup |
| CS hold after final SCLK falling edge | 3 oscillator rises | Allows the final synchronized edge to complete before frame cancellation |
| MOSI setup and hold around SCLK rise | 3 oscillator rises each | Tested with phase offsets and minimum-rate transfer |
| MISO update after SCLK rise | At most 3 oscillator rises | Two synchronizer stages plus synchronized edge detection |

With three oscillator rises for each SCLK half-period, the supported
simulation/RTL ceiling is 14.318180 MHz / 6 = **2.386 MHz SCLK**. This is a
conservative bound for the documented master sampling convention, not a board
or controller datasheet guarantee. The emulator master retains its average
56/9 oscillator rises per half-period, about **1.1506 MHz**. No SCLK clock is
created in the SDC; only the CS/SCLK/MOSI input-pin arcs into their three
first-stage synchronizer registers are false-pathed.

## Paddle calibration and snapshots

Pulse width is `(13*n + 1) * 14` oscillator rises. The `+1` preserves the
legacy first compare, so value zero is one PHI_0 period rather than zero
duration.

| Paddle value | Measured width, oscillator rises |
| ---: | ---: |
| 0 | 14 |
| 1 | 196 |
| 70 | 12,754 |
| 90 | 16,394 |
| 128 | 23,310 |
| 200 | 36,414 |
| 254 | 46,242 |
| 255 | 46,424 |

Directed tests measured the reset defaults 128/200/70/90, each listed value,
mid-measurement value changes, no retrigger while the C070/C073 strobe remains
active, and the simultaneous selector-3 completion / CPU trigger collision.
The active measurement retained its old snapshot; the next run used the new
value. Selector 8 updates all three button bits atomically. The full CPU/RTL
suite also reads buttons at C061–C063 and checks paddle charge/read behavior.

## EPM570T100C5 fit and TimeQuest

Quartus fitted the active `cpld_top` project for EPM570T100C5 with final timing
models. The owner-reported HW-0014 baseline is 399/570 logic elements, 62/76
pins and 0/1 UFM.

| Resource / check | HW-0014 baseline | HW-0015 result |
| --- | ---: | ---: |
| Logic elements | 399 / 570 | 507 / 570 (89%; 63 spare) |
| Pins | 62 / 76 | 62 / 76 |
| UFM | 0 / 1 | 0 / 1 |
| Setup slack, `CLK_14M` | — | +51.858 ns |
| Setup slack, generated `PHI_0` | — | +479.715 ns |
| Hold slack, `CLK_14M` | — | +1.078 ns |
| Hold slack, generated `PHI_0` | — | +1.649 ns |
| Minimum pulse width slack, `CLK_14M` | — | +34.654 ns |
| Minimum pulse width slack, `PHI_0` | — | +488.621 ns |

TimeQuest reports zero TNS for setup, hold and minimum pulse width. The
generated PHI_0 clock is 977.774 ns (1.02 MHz), with rise at 419.046 ns and
fall at 907.933 ns. The SDC uses the registered divider edge list `{13 27
41}`. It false-paths only the three asynchronous input ports to their
first-stage synchronizers; synchronized paths and related CPU/oscillator
register paths remain timed. No SCLK clock, broad asynchronous clock group,
bundled-data exception or fabricated pin delay was added.

Quartus still reports 30 unconstrained input ports and 36 unconstrained output
ports, no exact location assignment for the 62 user pins, and no supported
metastability report for MAX II. The internal setup/hold results are positive,
but package pinout, PCB delays, external SPI timing, oscillator tolerance,
reset release on the board and synchronizer MTBF remain unqualified. The
retained fit and timing reports are engineering evidence, not physical
sign-off.

## Review limits

- Source checkpoint `239fced51b9f7c5019242ea8a941d93d26a91b3f` contains the
  implementation, directed tests, SDC and protocol/architecture documentation.
- The full regression and Quartus reports are retained beside this report;
  `quartus/EPM570T100C5_20261206_234952/sources.sha256` records the exact
  Quartus input files.
- The source branch is submitted for review. No merge or ticket closure was
  performed; independent review, owner acceptance and hardware qualification
  remain outstanding.
