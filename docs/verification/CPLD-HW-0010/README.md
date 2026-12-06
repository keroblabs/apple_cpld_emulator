# CPLD-HW-0010 — Phase 1 single-SRAM verification

> Historical Phase-1 evidence. CPLD-HW-0012 supersedes the temporary
> `memory_controller_init()` ROM preload described in this report. Production
> startup is now poison-only and the host streams ROM over IOMEM; the current
> intermediate limitation and verification are documented in
> [`CPLD-HW-0012`](../CPLD-HW-0012/README.md). The results below remain intact
> as evidence for the earlier RTL and bus checkpoint.

**Result:** RTL and emulator implementation ready for independent review. The
required EPM570 Quartus compile/fit is **NOT TESTED** because neither a local
Quartus installation nor the configured remote build host was available. This
is an outstanding acceptance item; no timing closure or hardware qualification
is claimed.

## Revisions and environment

- Source repository: `keroblabs/apple_cpld_emulator`
- Working branch: `maxii-single-sram`
- Starting revision: `496a5089f749cd2fbc6985801ea345de42e44b0a`
- Implementation revision: `c23948ee7f8cbe30cd9980de71b5f4728ae0629a`
- Ticket repository branch: `factory-m1-apple-cpld`
- Target device: `EPM570T100C5`
- Tool versions: see [toolchain-versions.txt](logs/toolchain-versions.txt)

The starting source branch and revision matched the assignment, with no tracked
working-tree changes. Existing owner-created untracked files were left alone,
including `docs/sdl_module_code_review_2026-03-14.md`, `quartus/hardware/`,
`quartus/maxii/cpld_top.pin`, and `rtl_uart/`. The untracked pin file mentions
the retired `ROM_EN_N` signal, but the active QSF does not include that file;
the MAX II build script transfers only the tracked QPF/QSF/SDC/TCL and RTL.

The ticket and mandatory Phase 1 plan were read before implementation. The
implementation stayed within H01–H08; CPLD-FW-0003 and its production download
protocol remain out of scope.

## Implementation summary

The active RTL now models one 512 KiB SRAM. Physical bank 7 (`$70000–$7FFFF`)
stores the Apple ROM and six supported integrated slot ROM images. `$C073`
selection 6 reaches bank 7 as AUX6 only while `BOOT_ACTIVE`; selection 7
aliases AUX0. After `$C046`, selections 6 and 7 both mirror AUX0. Existing
`RAMRD`, `RAMWR`, `ALTZP`, language-card, `80STORE`, `PAGE2`, `HIRES`, slot
selection, CFFF retirement and lower address translation remain in the RTL
path.

Logical Apple and integrated slot ROM reads select SRAM bank 7. The former
parallel flash select and emulator flash driver/ownership fields were removed.
RTL explicitly suppresses physical bank-7 WE unless a granted RAM write
selects AUX6 during bootstrap. The emulator consumes sampled physical address,
SRAM CE, shared read/write strobes and the existing DATA ownership signals; it
does not reconstruct the bank or filter an RTL write.

The direct 256-byte synthesized diagnostic ROM remains in every active
Verilator and Quartus build. `$C046` still masks the handoff cycle, and the
existing keyboard event, six-byte MAIN SRAM trampoline and Apple vector path
are retained. Desktop `$C0Fx` IOMEM/SPI ownership is available during
bootstrap, with external slot-7 ownership restored after handoff. The separate
video observer now mirrors the AUX6-to-AUX0 transition independently from raw
CPU bus events.

### Files changed

- RTL/build: `rtl_single/mmu_addr.v`, `cpld_top.v`, `io_common.v`,
  `spi_iface.v`, `build.sh`, and `quartus/maxii/cpld_top.qsf`.
- Physical emulator and observer: `emulator/onboard/memory_controller.c/.h`,
  `board_service.c`, `rom_backing.c/.h`, the `cpld/rtl_*` bus/model bindings,
  and `emulator/rtl_video_ctrl/sw_switch.c`.
- Verification: onboard ROM, bus, peripheral, bootstrap and firmware tests;
  the new `fixtures/single_sram_bank7_write.asm`,
  `tests/hw0010_bank7_mutation_probe.cpp`, and
  `tests/test_hw0010_bank7_mutation.sh`; and the updated existing DATA-OE and
  remote-build checks.
- Architecture documentation: the active memory map, peripheral ownership,
  bootstrap, MAX II build and migrated ROM references in `docs/`.

The exact changed path list and commit stat are preserved in
[`source-changed-files.txt`](logs/source-changed-files.txt) and
[`source-commit-stat.txt`](logs/source-commit-stat.txt).
[`evidence-files.sha256`](evidence-files.sha256) records hashes for the
evidence files in this directory (excluding itself).

The inactive legacy `rtl_single/block_storage.v` remains in the repository and
is not instantiated or listed in the active Quartus QSF. Native UFM support
was not added.

## Temporary Phase 1 SRAM preload

The only Phase 1 initialization exception is
`memory_controller_seed_phase1_rom_bank()` in
`emulator/onboard/memory_controller.c`, called by `memory_controller_init()`
after `rom_backing_init()` and before CPU execution. It copies the first 64 KiB
of the canonical, prepared 128 KiB ROM export into physical SRAM addresses
`$70000–$7FFFF`. The copy is never called by a bus access and is not a runtime
read path. It must be removed in Phase 2 when the production IOMEM loader is
introduced; do not retain it as a fallback.

The exact 128 KiB canonical export and the exact 64 KiB initial SRAM bank image
are retained under [`firmware/`](firmware/). The 128 KiB export hash is
`5fd973147f31456b8ca034398d71a915a4b4fe0fdbc9146c3833c8611ebb0562`; the
initial 64 KiB bank hash is
`8b86134ff81422f5fae09a7042dfeb4033155abd812a2094ecbea06917d483f1`. The
prepared image contains the complete 32 KiB `apple_rom_bin`, all supported
slot regions, and deterministic reserved slot-0/slot-3 bytes. File sizes and
source/generated firmware SHA-256 values are in
[`source-and-firmware.sha256`](source-and-firmware.sha256).

## Verification commands and results

The final test logs are under [`logs/`](logs/). Development failures that
occurred while converting older CPU fixtures to perform the real diagnostic
ROM handoff are preserved as diagnostic logs; those fixtures were corrected to
use the normal SPI keyboard event and the final suites passed.

| Group | Result | Evidence |
| --- | --- | --- |
| V1 baseline and generated direct-ROM parity | **PASS** | Baseline build, regression and boot-ROM logs; `generated-boot-rom-check.log` |
| V2 bank selection, C073 aliases, MAIN/AUX, LC, video-page and post-handoff discovery | **PASS** | Final regression: seven AUX banks during bootstrap; six distinct AUX banks after handoff; selections 6/7 mirror AUX0 after `$C046` |
| V3 physical bank-7 CPU writes and protection | **PASS** | Integrated and desktop CPU each completed 1,050,909 bus cycles, 66,080 physical writes and 65,536/65,536 unique bank bytes with zero pattern mismatches. `$C046` masked its cycle; no later physical bank-7 write occurred. |
| V4 ROM selection, slot ownership, CFFF and physical DATA ownership | **PASS** | Final raw-pin/fixture checks, exact ROM byte checks, no-flash-driver model and collision negatives in `final-regression.log` |
| V5 desktop bootstrap IOMEM and handoff | **PASS** | Desktop C0Fx/SPI owner and mailbox flag checks before handoff; external slot-7 ownership and inert mailbox checks after handoff; integrated HDD regression |
| V6 diagnostic boot and Apple handoff | **PASS** | Direct boot-ROM POC executed in integrated and desktop modes with zero failures; full regression reached Apple startup and BASIC/ProDOS paths |
| V7 functional regression | **PASS WITH NOT-TESTED ITEMS** | Slot-7 HDD/ProDOS, BASIC `PRINT 6*7`, PR#3, slot-card ROM/IOSTB, external Disk II sector read, keyboard, video observer and paddle-trigger/DMA checks passed. PR#0 was not separately exercised; analog paddle-position behavior was not separately measured. |
| V8 production emulator/build and MAX II verification | **PARTIAL** | Final CMake and Verilator regressions and the mock MAX II build passed. Actual EPM570 Quartus compile/fit is **NOT TESTED**; see below. |
| V9 active-path review and scoped mutations | **PASS** | Active RTL/model contain no flash select or flash driver. The bad AUX6 alias and bad bank-7 WE-guard fixtures fail on raw physical pins; the existing DATA-OE mutation is still detected. |
| V10 evidence | **PASS** | This report, exact source revision, firmware artifacts, hashes and logs are present in this directory. Independent review and owner acceptance remain pending. |

Additional final results:

- `ROM bus and shared core`: **47,077 checks, 0 failures**.
- Slot-7 firmware CPU/RTL: **180 checks, 0 failures**.
- IOMEM HDD: **354 checks, 0 failures**.
- Desktop BASIC CPU: **7 checks, 0 failures**; desktop slot-card CPU: **6 checks, 0 failures**; external Disk II CPU: **5 checks, 0 failures**.
- Direct synthesized boot ROM: integrated and desktop modes both executed and handed off; **0 failures**.
- CMake application build, generated 256-byte ROM check, shell syntax checks and mock MAX II build tests passed.
- Negative DMA/reset/phase, driver conflict, denied write, out-of-range access and stale-image tests remain enabled. Expected failures printed by the two deliberate RTL mutation runs are test oracles; the mutation runner returns success only when each incorrect RTL variant is detected.

### Commands run

Final verification was run from the repository root on implementation revision
`c23948ee7f8cbe30cd9980de71b5f4728ae0629a`:

```sh
cmake --build build --parallel 4
python3 tools/generate_boot_poc.py --check
bash emulator/onboard/verification/run_tests.sh
BOOT_STORAGE_POC=1 bash emulator/onboard/verification/run_tests.sh
bash tests/test_hw0010_bank7_mutation.sh
bash tests/test_remote_maxii_build.sh
bash -n scripts/build-maxii.sh scripts/remote-fit-maxii.sh \
  tests/test_remote_maxii_build.sh tests/test_hw0010_bank7_mutation.sh \
  emulator/onboard/verification/run_tests.sh rtl_single/build.sh
SDL_VIDEODRIVER=dummy timeout --signal=INT 5s stdbuf -oL -eL \
  ./build/apple_cpld --desktop -w /tmp/cpld-hw0010-canonical-rom-export.bin
bash scripts/build-maxii.sh epm570
```

The final `build-maxii.sh` attempt is the one recorded as NOT TESTED above; the
mock build script validates runner behavior and does not constitute a
Quartus compile.

### V8 Quartus fit and timing

The assigned command was `bash scripts/build-maxii.sh epm570`. The sandboxed
attempt could not use the local SSH configuration because of its ownership and
permissions. The authorized unsandboxed retry reached the SSH client but failed
with `ssh: connect to host devel-rtl port 22: No route to host`. No `quartus_sh`,
`quartus_map`, `quartus_fit`, or `quartus_sta` executable is installed locally.
The attempt logs and local availability check are preserved in `logs/`.

The project owner reported the previous direct-ROM POC fit as **441/570 logic
elements, 63/76 pins and 0/1 UFM**. That is a reported comparison point only;
it was not independently reproduced in this environment. There is no measured
Phase 1 Quartus fit, pin report, clock report, setup/hold report or warning
summary in this evidence bundle. Timing closure is therefore **NOT TESTED**,
and no physical board or timing sign-off is claimed. Re-run the actual fit on
`devel-rtl` (or an equivalent Quartus 25.1 host) against implementation
revision `c23948ee7f8cbe30cd9980de71b5f4728ae0629a` before treating V8 as
complete.

## Media integrity

Tests used disposable image copies. The repository HDD and Disk II images had
identical before/after SHA-256 values:

| Original image | SHA-256 before and after |
| --- | --- |
| `images/harddrive/hdd_01.bin` | `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4` |
| `images/discs/solo-flight.dsk` | `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4` |

## Review state

No merge, push, ticket closure, Phase 2 loader or IOMEM download protocol was
started. The implementation commit is local and unreviewed. Independent
review and owner acceptance remain pending. Actual EPM570 fitting/timing is an
open verification item; PR#0 and analog paddle-position regression are also
not separately tested as noted above.
