# CPLD-HW-0016 — PH3 and CPU bus timing

**Status:** HW-0016 implementation, required regression, EPM570T100C5 fit and
TimeQuest run are complete. Submitted to the ticket repository as REVIEW after
the source/evidence checkpoint commit. No board timing sign-off is claimed.

## Source identity and environment

- Source branch: `maxii-bus-work`.
- Approved source baseline: `de54110e471c54201b287af2c4780c2e98a60af1`.
- Ticket branch baseline: `factory-m1-apple-cpld` at
  `c7e67585cb880bad57da08de5c183a1c411ab8d9`.
- Local baseline verification used Verilator 5.045 devel
  (`v5.044-96-g30e6cd909`), GCC 15.2.1, CMake 3.31.6 and Python 3.13.11.
- Exact implementation commit: `7bac310fa0763fd7c1b9b609304c703438d7459e`.

The owner-provided assignment and architecture are in
`attachments/apple-cpld/prompt_hw-0016_em-0001.md` and
`attachments/apple-cpld/cpu-bus-timing-architecture.md` in the ticket
repository. The baseline report is
[`CPLD-HW-0015`](../CPLD-HW-0015/README.md).

## Implementation

The internal `/14` divider remains free-running. New internal PH3 copies
PHI_0 one complete CLK_14M rising-edge period later on both transitions. The
physical CPU output is now `PHI2_O = PHI_0 & DMA_N`; PH3 is not a package pin.
The top-level physical DATA gate, SRAM `BUS_RD_N`, and external read selects
use the delayed read phase. `BUS_WR_N` and external write selects remain
inside PHI2. CE and address decode remain continuous, and physical bank 7
protection is unchanged.

IOMEM write payload and retained keyboard payload are captured at +2 master
periods after PHI2 rises. The emulator can publish its new write byte at +T
before this capture point. CFFF release is captured while the address is
valid and committed when PH3 falls, after the post-PHI2 read sample. SPI
framing, mailbox protocol, LS259 behavior, language-card sequencing, speaker
and cassette effects, paddle calibration, reset and DMA rules remain intact.

The detailed consumer-by-consumer decisions and evidence are in
[`rtl-timing-audit.md`](rtl-timing-audit.md).

## Baseline and post-change verification

The baseline full onboard run passed with no functional failures. It exercised
both integrated and desktop poisoned-SRAM cold boots, Stage 0 and Stage 1,
the 57,627-byte receive sequence, 256-byte Stage 1, 57,344-byte ROM image,
IOMEM/SPI, HDD/ProDOS, desktop BASIC, keyboard, video soft switches, slots and
Disk II. Original media hashes were unchanged:

- HDD: `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`
- Disk II: `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`

The baseline and post-change raw output are retained in `logs/`. The full
post-change regression passed; both production cold boots retained the same
cycle counts as baseline. Same-host wall times varied with host load and are
reported as observed, not as a performance claim.

| Command | Result | Evidence |
| --- | --- | --- |
| `TRACE_OUTPUT=docs/verification/CPLD-HW-0016/traces/clock-phases.vcd bash tests/test_clock_block.sh` | PASS; divider and both PH3 edges checked | [Clock VCD](traces/clock-phases.vcd), [log](logs/clock-block-ph3.log) |
| `bash tests/test_mailbox_cdc.sh` | PASS; 162 mailbox/SPI checks | [log](logs/mailbox-cdc-ph3.log) |
| `bash tests/test_paddle_block.sh` | PASS; 181,788 paddle timing/snapshot checks | [log](logs/paddle-ph3.log) |
| Verilator top-level lint | PASS | [log](logs/verilator-lint-ph3.log) |
| Production Verilator model build | PASS | [log](logs/verilator-production-ph3.log) |
| Regenerate CMake-linked `Vcpld_top` model, then clean CMake build | PASS | [model log](logs/verilator-cmake-model-ph3.log), [build log](logs/cmake-build-ph3.log) |
| `python3 tools/generate_boot_poc.py --check` | PASS | [log](logs/generator-check-ph3.log) |
| `bash tests/test_remote_maxii_build.sh` | PASS; mock remote-driver path only | [log](logs/quartus-mock-ph3.log) |
| `bash emulator/onboard/verification/run_tests.sh` | PASS; both poisoned-SRAM production boots, integrated/desktop functional suites, HW-0009/HW-0010 regressions and seven HW-0016 mutations completed | [full log](logs/full-regression-ph3.log) |

Post-change integrated cold boot: 3,515,951 CPU cycles, 5,568,048 bus
cycles, 77,952,672 oscillator cycles and 274,290 SPI frames in 14.31 s.
Desktop cold boot: 3,535,671 CPU cycles, 3,693,496 bus cycles, 51,708,944
oscillator cycles and 180,800 SPI frames in 16.46 s. Each received 57,627
bytes and wrote 172,539 bytes to protected logical ROM bank 7. The timing
probe passed with zero failures and wrote the per-edge CSV trace below.

The production CMake model must be regenerated because `cmake/CMakeLists.txt`
links the generated model under the ignored `rtl_single/obj_dir/`. The
generation is done from the same `rtl_single/*.v` source list used by the
production target; the clean CMake build then links `apple_cpld` against that
fresh model.

## Directed timing and mutation evidence

The onboard regression writes an edge-by-edge CSV containing PHI2_O, PH3,
PHI_0, address/RW, DATA, actual CPLD output enable, logical DATA_EN_N, SRAM
CE/RD/WR, translated address and IOMEM payload. It probes selected SRAM
reads, PHI2-only writes, Stage 0 physical drive, and IOMEM `00`/`FF` writes
published after +T and captured at +2T. See
[`cpu-bus-timing.csv`](traces/cpu-bus-timing.csv).

`tests/test_hw0016_timing_mutations.sh` builds a clean disposable RTL copy and
seven independent faulty RTL copies. The clean copy passes; every faulty copy
fails a named timing assertion for its intended defect:

| Mutation | Targeted failure |
| --- | --- |
| SRAM read enable uses PHI_0 | Read strobe is active before PH3 and does not hold through its tail |
| CPLD output gate uses PHI_0 | Physical pin driver enables before PH3 |
| Stage 0 loses its delayed read select | Stage 0 driver releases during the PH3 tail |
| IOMEM captures at +T | Poison byte is captured before the valid publication boundary |
| SRAM WE uses PH3 | WE remains asserted after PHI2 falls |
| CFFF retires at PHI2 fall | Integrated slot-ROM read is lost before the sample boundary |
| IOMEM read side effect clears data early | Pending read byte is invalid at the PH3 sample |

The detailed commands and each mutation’s exact edit are retained in
[`mutations/results.txt`](mutations/results.txt) and the per-build/per-run
logs beside it. Existing HW-0009 physical DATA ownership and HW-0010 bank 7
mutations remain part of the full onboard runner.

## Resource and physical timing qualification

HW-0015 used 507/570 logic elements, 62/76 package pins and 0/1 UFM. Its
reported setup/hold slack was +51.858/+1.078 ns for CLK_14M and
+479.715/+1.649 ns for generated PHI_0. The post-change EPM570T100C5 fit
passed with 509/570 logic elements, 62/76 pins and 0/1 UFM. Current internal
setup/hold slack is +52.147/+1.078 ns for CLK_14M and +480.912/+1.659 ns for
PHI_0; minimum pulse-width slack is +34.654 ns and +488.621 ns respectively.
These internal sequential-path margins are positive. The implementation adds
two logic elements and no package pins over HW-0015.

The successful run used Quartus Prime 25.1std.0 Build 1129, target
EPM570T100C5, command `bash scripts/build-maxii.sh epm570`, result directory
`build/rtl-maxii/EPM570T100C5_20261208_230042`. The retained report set is
[`Quartus fit and TimeQuest evidence`](quartus/EPM570T100C5_20261208_230042/cpld_top.fit.rpt),
[`TimeQuest report`](quartus/EPM570T100C5_20261208_230042/cpld_top.sta.rpt),
[`fit summary`](quartus/EPM570T100C5_20261208_230042/cpld_top.fit.summary),
[`timing summary`](quartus/EPM570T100C5_20261208_230042/cpld_top.sta.summary),
[`effective SDC`](quartus/EPM570T100C5_20261208_230042/cpld_top.sdc),
[`Quartus source hashes`](quartus/EPM570T100C5_20261208_230042/sources.sha256),
and the directory's `SHA256SUMS` manifest. The report clock table recognizes
PH3 as generated and constrained at 977.774 ns, with rising edge at 488.887 ns
and edge list `{15 29 43}`. PHI_0 is also 977.774 ns, rising at 419.046 ns;
the 69.841 ns offset matches one CLK_14M period. Quartus merged the equivalent
PH3 register into `slot_control.phi0_sampled`; the SDC targets that retained
register first and falls back to the PH3 register name. The final build has no
ignored-filter warning. TimeQuest does not list a PH3 setup/hold row because
the phase is used to qualify combinational bus outputs rather than clock an
internal sequential endpoint.

The fitter still warns that exact package locations are absent for all 62
pins. TimeQuest lists 30 unconstrained input ports and 36 unconstrained output
ports because the project has no board pin and I/O delay data. There are no
new broad timing exceptions or fabricated external delays. The report is a
successful logic fit with internally constrained synchronous paths, not a
complete timing closure or physical qualification.

At 3.3 V ±10%, WDC Table 6-3 (specified at 8 MHz) gives tACC ≥70 ns,
tAH ≥10 ns, tADS ≤40 ns, tPWH ≥62 ns, tPWL ≥63 ns, tDHR ≥10 ns,
tDSR ≥15 ns, tMDS ≤40 ns and tDHW ≥10 ns. See the [W65C02S datasheet,
Table 6-3](https://www.wdc65xx.com/wdc/documentation/w65c02s.pdf#page=25).
The 14.318180 MHz master period is 69.841 ns; PHI2 high and low are each
488.887 ns, with PH3 delayed by one master period. The CPU clock pulse widths
exceed the cited minima. PH3 keeps the read-enable aperture open into the
post-PHI2 interval, but it does not promise that the CPU holds the old address
for the full tail: WDC specifies only 10 ns minimum address hold after the
clock transition. The emulator fixture retains its transaction address and
does not model nanosecond CPU output transitions, so its directed result is
functional evidence rather than a physical bus measurement.

The SRAM write strobe remains within PHI2 and deasserts at PHI2_O fall; the
directed probe confirms it never extends into PH3. The IOMEM probe verifies
that the delayed emulator byte published at +T is captured at +2T, within the
PHI2 high interval. However, without an identified SRAM part and speed grade,
the exact SRAM address access, data hold, write pulse, setup/hold and output
disable requirements cannot be checked against the 488.887 ns phase budget.
No fitted I/O delay data quantifies address arrival, WE termination skew,
read-data arrival/hold, bus turnaround, package delay, PCB skew or the timing
of external cards. The design therefore needs the actual SRAM marking and
board schematic/lengths, package pin map, electrical loading/voltage and
external-device timing before those physical paths can be qualified.

The SDC constrains CLK_14M and generated PHI_0/PH3, with only the asynchronous
SPI input-to-first-stage arcs excepted. Positive internal TimeQuest slack does
not close SRAM or package/board paths. No exact SRAM part, PCB propagation
data, CPU load/voltage measurement or external-card timing specification is
available in the tracked project.

## Ticket handoff

The canonical ticket and task index are submitted as `REVIEW` after the
implementation and evidence commits. The ticket note records the exact source
checkpoint from which EM-0001 begins. Do not merge or close the ticket.
