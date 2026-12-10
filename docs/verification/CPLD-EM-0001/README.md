# CPLD-EM-0001 — delayed CPU writes and post-PHI2 completion

**Status:** F01–F03 review follow-up complete and submitted for review. Owner
acceptance, merge, closure, and physical sign-off remain pending.

## Source identity and environment

- Source branch: `maxii-bus-work`.
- Review follow-up code commit: recorded in the canonical CPLD-EM-0001 ticket;
  this correction is based on the preserved `3038f57` checkpoint.
- Exact EM-0001 starting baseline: HW-0016 source/evidence checkpoint
  `b881488eb8abaadd9304f0a575925ab39c11157c`.
- HW-0016 RTL implementation in that checkpoint: `7bac310fa0763fd7c1b9b609304c703438d7459e`.
- EM-0001 implementation commit: `d7ebf2252ea9cf00f8f3b4c22d5aaf64afb32fae`.
- Toolchain: Verilator 5.045 devel (`v5.044-96-g30e6cd909`), GCC 15.2.1,
  CMake 3.31.6 and Python 3.13.11.
- Full regression command:
  `stdbuf -oL -eL bash emulator/onboard/verification/run_tests.sh`.
- Clean CMake build:
  `cmake -S cmake -B /tmp/cpld-em0001-cmake -DCMAKE_BUILD_TYPE=Release`, then
  `cmake --build /tmp/cpld-em0001-cmake --clean-first -j2`.
- Boot image check: `python3 tools/generate_boot_poc.py --check`.

Raw output is retained in [`logs/`](logs/), the directed edge trace in
[`traces/cpu-bus-timing.csv`](traces/cpu-bus-timing.csv), and disposable
mutation results in [`mutations/`](mutations/).

## Implemented bus timing

The central Verilator coordinator now advances one real `CLK_14M` transition
at a time and runs the memory bus observer after both rising and falling
edges. `rtl_model_step_oscillator()` still advances one rising edge per normal
step. When the CPU completion sample occurs on the intervening falling edge,
the scheduler returns there without adding another clock edge. SPI pin work
remains on oscillator rising edges.

| Boundary | Model action |
| --- | --- |
| CPU request during low phase | Set address and R/W. Keep requested write byte private; numeric DATA contains poison and `cpu_driver_valid` is false. |
| Actual `PHI2_O` rising edge | Record the edge and arm write publication. A write remains invalid on this edge and the following master falling edge. |
| One full master period after PHI2 rise (`+T`) | After evaluating the actual master rising edge, publish the requested byte and settle DATA with `eval()` without another clock transition. |
| Physical SRAM CE/WE termination during PHI2 | Track physical DATA ownership, CPU byte and SRAM address across the active write phase. Reject extra drivers, invalid strobes or changing write pins before mutating SRAM; commit the validated byte once at the real CE/WE termination. Capture final selects before they deassert; release the CPU driver at PHI2 fall. |
| Half a master period after PHI2 fall (`+T/2`) | On the next master falling edge, check reset/DMA grant and that WE is inactive. Capture the current physical CPLD DATA enable/value, mark the transaction valid, and finish the scheduler request. |
| Board-service completion | Service the current external read or captured write transaction, resolve the current SRAM/CPLD/external drivers, notify the video observer once, and call `rtl_cpu_complete()` once. |

`cpu_bus_valid` now means that the scheduler completed the granted bus sample;
it is no longer derived from RESET and the current PHI2_O level. The sample
intentionally occurs with PHI2_O low and PH3 active.

The resolver counts physical drivers and rejects contention even when two
drivers carry the same byte. `resolved_data_valid` is independent of the
numeric value: a valid zero is distinct from the deterministic numeric zero
used for an undriven open bus. SRAM reads use current RTL CE, RD, translated
address and the modeled physical SRAM contents. CPLD reads use the actual
`DATA__en` and `DATA__out` at the sample. External reads call the existing
device interface at that boundary using the current selects; write callbacks
use the captured pre-termination address/data/select pins. No read value is
cached at PHI2 fall, and no missing driver is repaired by the host.

Reset/DMA denial cancels the pending request without completing the CPU cycle
or applying a CPU-side peripheral/video transaction. The oscillator and
oscillator-domain SPI service continue to progress. The existing watchdog and
one-cycle CPU accounting remain in place.

## Scheduler and data-capture audit

The completion and write-data path was checked end-to-end:

1. `board_service_cpu_cycle()` calls `rtl_cpu_execute()` and presents that
   request to `rtl_model_iterate()`.
2. `rtl_model_iterate()` waits for the actual PHI2_O low setup, calls
   `cpu_bus_request()`, and lets the central scheduler observe both clock
   edges until `memory_bus_latch()` reports the post-PHI2 sample.
3. `cpu_bus_request()` keeps the write byte invalid until `+T`;
   `memory_bus_latch()` tracks the physical output enable, CPU byte and
   translated address while SRAM WE is active, validates exclusive ownership
   before mutation, then captures the pre-release write cycle and commits once.
4. `cpu_bus_capture()` runs only at `+T/2` after PHI2 fall. It records actual
   DATA pin output-enable/value and does not invent SRAM or external drivers.
5. After the granted sample, `board_service_cpu_cycle()` calls external
   devices, the SRAM model and physical resolver before advancing the CPU.
   It does not call `rtl_cpu_complete()` for an aborted or DMA-denied request.

The broader active-RTL timing consumer audit remains in
[`CPLD-HW-0016/rtl-timing-audit.md`](../CPLD-HW-0016/rtl-timing-audit.md). EM-0001
does not alter RTL; all phases, boot/IOMEM/SPI captures, CFFF hold, memory
mapping, peripheral strobes, paddles, LS259, language-card and edge-triggered
side effects remain at the audited HW-0016 source checkpoint.

The CPU model still holds address and R/W for its simplified transaction
interval. It does not model nanosecond CPU output transitions; PH3 therefore
does not imply that real hardware holds the old address for the complete
read-tail interval.

## Reviewer follow-up findings (2026-12-10)

The correction starts from the preserved source/evidence checkpoint `3038f57`.
The source RTL was not changed.

| Finding | Result |
| --- | --- |
| F01 — Validate SRAM write ownership before mutation | `memory_bus_latch()` now records CPLD DATA output-enable state on every master edge, detects contention or changing address/data throughout the active SRAM write phase, verifies the terminating CE/WE and read strobes, and only then calls `memory_controller_commit_write()`. A disposable RTL mutation that drives CPLD DATA during SRAM WE aborts before commit; the probe reports the physical SRAM sentinel still `$A0`. |
| F02 — Exercise early address and R/W changes in the PH3 tail | The trace and external card fixture cover `$C090`→`$C200` (DEVSEL→IOSEL), `$C400`→`$C800` (IOSEL→IOSTB), and read→write direction change after PHI2 fall. The fixture follows the new address and returns `$82` and `$F4`; the direction change releases DEVSEL/IOSEL/IOSTB/C0BX and the CPLD DATA output-enable. The host CPU request remains the original address/RW through its simplified completion interval, which the trace records separately from live RTL pins. |
| F03 — Verify missing drivers through production CPU completion | The clean `board_service_cpu_cycle()` probe completes an SRAM fetch and a synthesized boot-ROM fetch through `rtl_cpu_complete()`. Separate temporary PHI2-instead-of-PH3 mutations fail at the production post-PHI2 sample with `CPU_BUS_VALID=1`: missing SRAM `BUS_RD_N` and missing CPLD DATA output-enable are both rejected before the CPU core accepts the read. |

The full onboard regression exited 0 with 47 directed EM timing checks. The
clean CMake build and boot image generator check passed. Since no RTL changed,
Quartus was not rerun. The follow-up raw log and mutation outputs are in
[`review-followup-regression.log`](logs/review-followup-regression.log),
[`mutations/results.txt`](mutations/results.txt), and
[`mutations/production-results.txt`](mutations/production-results.txt). The
expanded trace records request and live pin address/RW separately, plus
DEVSEL/IOSEL/IOSTB/C0BX and driver state at each tail edge.

## Verification results

| Verification | Result | Evidence |
| --- | --- | --- |
| Original onboard regression | PASS; command exited 0 | [`full-regression.log`](logs/full-regression.log) |
| Review follow-up full onboard regression | PASS; command exited 0; integrated and desktop CPU/bus/oscillator/SPI counts unchanged | [`review-followup-regression.log`](logs/review-followup-regression.log) |
| Directed PHI2/PH3 and IOMEM timing | HW-0016: 27 checks, 0 failures | Full regression log |
| Original directed EM write/read timing | 21 checks, 0 failures; includes `00`, `FF`, open bus and a live read-source change during the PH3 tail | Original full regression log |
| Review follow-up directed EM timing | 47 checks, 0 failures; adds early address/RW changes and external select traces | Follow-up regression log and [edge trace](traces/cpu-bus-timing.csv) |
| Production completion probes | PASS for SRAM `$0200` and boot ROM `$FFC0` CPU fetches | Follow-up regression log |
| Integrated/desktop common ROM bus | 47,116 checks, 0 failures; both shared cores report 16,547 checks, 0 failures | Full regression log |
| Clock/phase test | PASS; PHI_0 /14 divider and both PH3 edges delayed one master period | Full regression log |
| Mailbox/SPI CDC | PASS; 162 checks | Full regression log |
| Paddle timing/snapshots | PASS; 181,788 checks | Full regression log |
| Production CMake build | PASS; clean build reached 100%; existing unused-variable warnings in XA assembler sources | [`review-cmake-build.log`](logs/review-cmake-build.log) |
| Boot image generator | PASS | [`review-boot-generator-check.log`](logs/review-boot-generator-check.log) |
| HDD, BASIC, slot card and Disk II | PASS; ProDOS returned to BASIC prompt, desktop BASIC `PRINT 6*7` returned 42, Disk II sector matched | Full regression log |
| Production reset recovery | PASS; 63 checks, 0 failures across seven recovery cut points | Full regression log |
| Media preservation | PASS; source HDD and Disk II SHA-256 values unchanged | Full regression log |

The regression retains the original receive and boot requirements: 57,627
received bytes, 256 Stage 1 bytes, 57,344 ROM image bytes, and the expected
production boot and transfer counts. The raw log includes deliberate negative
fixtures that print failure/abort diagnostics; the harness treats those as
passing only when the intended guard is triggered. The top-level regression
exited successfully.

### Timing mutations

The original submission covered eight targeted faults. The review follow-up
adds one pre-commit contention fault and two production missing-driver faults.
Each mutation uses a disposable RTL or scheduler copy; production source stays
untouched. All clean probes pass and all eleven targeted faults are detected:

| Mutation | Intended detected failure |
| --- | --- |
| SRAM read uses PHI2 instead of PH3 | SRAM read-enable timing assertion |
| CPLD DATA OE uses PHI2 instead of PH3 | Physical DATA driver is absent before/through the required PH3 window |
| Stage 0 read hold is lost | Stage 0 physical read driver releases during PH3 tail |
| IOMEM captures at `+T` | Poison byte captured before valid publication |
| SRAM WE extends into PH3 | Write-termination timing assertion |
| CFFF retires at PHI2 fall | Slot ROM ownership is lost before the sample boundary |
| IOMEM read side effect clears early | Required pending data disappears before the sample |
| Emulator caches read data at PHI2 fall | Live DATA source changes from `A5` to `5A`; the post-PHI2 assertion detects the stale value |
| CPLD DATA output overlaps an SRAM write | Write-phase contention is rejected before commit; SRAM sentinel remains `$A0` |
| SRAM read gate uses PHI2 instead of PH3 in production probe | `board_service_cpu_cycle()` rejects selected SRAM read without `BUS_RD_N` at `CPU_BUS_VALID=1` |
| CPLD read output-enable uses PHI2 instead of PH3 in production probe | `board_service_cpu_cycle()` rejects selected boot-ROM read without CPLD DATA output-enable at `CPU_BUS_VALID=1` |

The seven RTL mutations each failed their named timing assertion. The
emulator cache mutation failed the focused live-physical-sample assertions;
the clean scheduler probe passed. The F01 contention and F03 production
mutations failed at their intended pre-mutation/sample validators. See
[`mutations/results.txt`](mutations/results.txt),
[`mutations/production-results.txt`](mutations/production-results.txt), and
their build/probe logs.

## Performance and preserved behavior

The comparison uses the HW-0016 full regression on the same host before EM
changes (14.31 s integrated, 16.46 s desktop) and the final run here. CPU,
bus, oscillator and SPI frame counts are unchanged; host wall time increased
with the additional bus sampling/service work.

| Mode | Baseline CPU / bus / oscillator / SPI counts | Baseline time | Final counts | Final time | Change |
| --- | --- | ---: | --- | ---: | ---: |
| Integrated | 3,515,951 / 5,568,048 / 77,952,672 / 274,290 | 14.31 s | Same | 19.09 s | +4.78 s (+33.4%) |
| Desktop | 3,535,671 / 3,693,496 / 51,708,944 / 180,800 | 16.46 s | Same | 19.24 s | +2.78 s (+16.9%) |

The original media hashes remain HDD
`430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4` and Disk
II `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`.

## Hardware timing scope and limitations

No RTL changed after HW-0016, so the EPM570T100C5 fit/TimeQuest evidence at
the source checkpoint remains applicable: 509/570 logic elements, 62/76
package pins, 0/1 UFM; CLK_14M setup/hold slack +52.147/+1.078 ns and PHI_0
+480.912/+1.659 ns. Quartus was not rerun for this C/C++-only EM change.
The complete report, constraints and fit logs are in
[`CPLD-HW-0016`](../CPLD-HW-0016/README.md).

This work verifies functional scheduling against the synthesized RTL model.
It does not qualify board-level timing. The exact SRAM part/speed grade,
package pin locations, PCB propagation/skew, electrical loading, and external
card timing remain unavailable. The current project has unconstrained board
I/O paths; internal TimeQuest slack is not SRAM, package or peripheral timing
sign-off.

## Ticket handoff

Implementation commit `d7ebf2252ea9cf00f8f3b4c22d5aaf64afb32fae` is based on
the reviewed HW-0016 checkpoint above. The ticket and task index record the
final source evidence checkpoint and review status. No merge or closure was
performed.
