# CPLD-HW-0014 verification report

**Result:** implementation and available evidence submitted for review. This is
not a hardware sign-off.

**Source repository:** `apple_cpld_emulator`, branch `maxii-spi-slave`  
**Baseline:** `7d77529a86c619add5542a3173bf3a2f46cb37ac`  
**Implementation and raw evidence checkpoint:**
`6e2e957c8d6dfe6d901d066ad098fa975112c8d9`  
**Host:** `devel`, Linux 6.18.10-100.fc42.x86_64  
**Tools:** see [`toolchain.txt`](toolchain.txt)

## Change summary

The Verilated top now uses `CLK_14M` and the same generated `/14`
`clock_block` as hardware. `PHI_0` remains internal to RTL and is exposed to
the host only as a read-only Verilator observation. The scheduler evaluates
both master-clock phases, drives CPU address/direction/write data in the
physical low phase, captures the bus during `PHIO_0` high, and acknowledges
the CPU after the generated falling edge has committed writes and soft-switch
effects. Reset advances four generated `PHI_0` periods while asserted. DMA
suppresses `PHIO_0` without stopping the internal divider; denied requests do
not invent a bus cycle.

Top-level fixtures and mutation probes now advance `CLK_14M` rather than
driving `PHI_0`. The CMake include list also includes Verilator's `vltstd`
headers, which the generated model requires. The current build guide no
longer defines the removed `VERILATOR_RUN` clock bypass.

The hardware-facing SPI RTL and wire format were not redesigned in this
checkpoint. The emulator's external SPI master retains five CS-high
initialization clocks, the 13-bit frame and legacy trailing clock. Its
fractional oscillator scheduler preserves the prior average serial rate.

## Verification results

| Command / procedure | Result | Evidence |
| --- | --- | --- |
| Baseline `bash emulator/onboard/verification/run_tests.sh` at `7d77529` | PASS | [`baseline-regression.log`](logs/baseline-regression.log) |
| Same baseline suite with temporary diagnostic counters for comparison | PASS | [`baseline-instrumented.log`](logs/baseline-instrumented.log) |
| `bash tests/test_clock_block.sh` | PASS; divide-by-14, seven master rises per half-period, startup low | [`clock-block-final.log`](logs/clock-block-final.log) |
| `python3 tools/generate_boot_poc.py --check` | PASS | [`boot-generator-final.log`](logs/boot-generator-final.log) |
| `verilator --lint-only -Wall -Wno-UNUSEDPARAM --pins-inout-enables --top-module cpld_top -Irtl_single rtl_single/*.v` | PASS | [`verilator-lint.log`](logs/verilator-lint.log) |
| Production Verilator model build from the Quartus source list, without `VERILATOR_RUN` | PASS | [`verilator-production-build.log`](logs/verilator-production-build.log) |
| `cmake -S cmake -B cmake/build` and clean parallel CMake build | PASS after adding the Verilator `vltstd` include directory | [`cmake-build-final.log`](logs/cmake-build-final.log) |
| `bash emulator/onboard/verification/run_tests.sh` | PASS; both cold boots, ProDOS/HDD, keyboard, desktop BASIC, Disk II and mutation checks; 47,116 ROM/shared-core checks, zero failures | [`final-regression.log`](logs/final-regression.log) |
| `bash tests/test_mailbox_cdc.sh` | FAIL at `tests/mailbox_cdc_tb.v:47`, assertion `stopped-clock reset`; matches the known `d759be6` baseline defect carried into HW-0015 | [`mailbox-cdc-final.log`](logs/mailbox-cdc-final.log) |
| `bash scripts/build-maxii.sh epm570` | Quartus analysis, fit, assembler and timing report generation succeeded; TimeQuest reports unmet timing requirements | [`maxii-fit.log`](logs/maxii-fit.log), retained reports below |

The first scheduler regression exposed stale host-side bus-driver metadata on
a DMA-denied request; the denied/cancelled path now captures the actual RTL
pin state. The first CMake build exposed the missing `vltstd` include path.
Both were corrected and the final runs above passed. The initial logs remain
for traceability. Log checksums are in [`logs/SHA256SUMS`](logs/SHA256SUMS).

The final onboard run confirmed these source media hashes were unchanged:

- HDD: `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`
- Disk II: `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`

## Clock and throughput comparison

The paired baseline below was run on the same host and toolchain. The
baseline-only diagnostic counters were added in a temporary checkout at the
baseline commit; they count existing scheduler ticks and completed frames and
do not change bus or SPI behavior. The post-change counters observe generated
oscillator rises and completed frames.

| Cold boot mode | CPU cycles, baseline → new | Bus cycles, baseline → new | Old scheduler ticks | New `CLK_14M` rises | SPI frames, baseline → new | Wall time, baseline → new |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Integrated / ProDOS and HDD | 3,515,951 → 3,515,951 | 5,592,624 → 5,592,624 | 50,333,616 | 78,296,736 | 275,519 → 275,519 | 2.59 s → 6.71 s |
| Desktop / BASIC | 3,535,671 → 3,535,671 | 3,693,496 → 3,693,496 | 33,241,464 | 51,708,944 | 180,800 → 180,800 | 2.62 s → 7.13 s |

Every baseline bus cycle used nine scheduler ticks. Every new bus cycle used
fourteen `CLK_14M` rising edges, one complete generated `PHI_0` period. CPU
cycle totals, bus-cycle totals, received bytes and completed SPI frames stayed
the same. The oscillator-accurate scheduler runs about 2.6–2.7 times slower
in this cold-boot measurement; correctness takes priority in HW-0014.

The old SPI master toggled each half-period every four scheduler ticks. At
nine old scheduler ticks per bus period and fourteen master rises per
generated bus period, its average half-period is
`4 × 14 / 9 = 56/9` master-clock rises. The new fractional scheduler also
averages `56/9` rises per half-period (six rises for seven intervals, seven
rises for two intervals). At the nominal 14.318180 MHz oscillator this is
approximately 1.1506 MHz SPI. This is the emulator's preserved rate, not a
qualified board SCLK limit; HW-0015 owns external-input timing qualification.

The directed scheduler test passed 35 checks. It verifies reset clock
progression, DMA suppression with a running divider, no acknowledged DMA
cycle, exactly fourteen oscillator rises per CPU bus cycle, high-phase pin
capture, falling-edge completion, one C030 effect per access, and a complete
SPI frame interleaved with CPU reads. It observed one SPI frame over 280
oscillator rises in that directed exchange.

## EPM570T100C5 fit and timing

Quartus Prime Lite 25.1std.0 Build 1129 completed the active MAX II project.
The Fitter reports **399/570 logic elements**, **62/76 pins**, and **0/1 UFM**.
The generated pin report is retained for evidence, but Quartus reports no
exact location assignment for all 62 user pins.

TimeQuest did **not** meet all timing requirements:

| Check | Slack |
| --- | ---: |
| Setup, `SPI_CLK` | −7.960 ns |
| Setup, generated `PHI_0` | −2.509 ns |
| Setup, `CLK_14M` | +66.966 ns |
| Hold, generated `PHI_0` | −2.799 ns |
| Hold, `SPI_CLK` | +1.386 ns |
| Hold, `CLK_14M` | +1.686 ns |

The retained [SDC](quartus/EPM570T100C5_20261206_223425/cpld_top.sdc)
constrains nominal clocks only. It intentionally supplies no fabricated pin
locations or I/O delays and no broad asynchronous clock exception. The fit
therefore records logic feasibility and the current timing failures; it does
not establish package pin compatibility, PCB timing, CDC safety, electrical
operation or board behavior. Quartus reports and source hashes are under
[`quartus/EPM570T100C5_20261206_223425/`](quartus/EPM570T100C5_20261206_223425/).

## Review limits and carry-forward

- The stopped-SCLK reset assertion still fails. HW-0014 leaves the SPI RTL
  unchanged; HW-0015 must make the failure pass without weakening the test.
- Negative SPI and PHI_0 setup/hold slack remains visible. HW-0014 does not
  claim timing closure or physical sign-off.
- No board-specific pin map or external I/O delays were provided, and no
  hardware was programmed or measured.

The exact committed implementation checkpoint is
`6e2e957c8d6dfe6d901d066ad098fa975112c8d9` on `maxii-spi-slave`. The change is
submitted for independent review; merging and closure remain owner actions.
