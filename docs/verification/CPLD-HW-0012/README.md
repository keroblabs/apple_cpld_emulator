# CPLD-HW-0012 — IOMEM ROM stream and preload removal

**Checkpoint:** implementation complete; submitted to the owner for review
before starting CPLD-FW-0003. The exact implementation commit SHA is recorded
in the CPLD-HW-0012 ticket's Commits table. No merge or closure is performed.

## Scope and result

The host counterpart registers `BOOT_DOWNLOAD` at opcode `$10` in the existing
IOMEM command dispatcher. After the existing `$60` acknowledgement, it returns
status `$00`, big-endian payload length `$E013`, six approved page records and
one END byte. Each callback produces one byte from the canonical prepared
image; there is no second ROM copy or write to modeled SRAM. The command is
available in integrated and desktop modes; HDD commands `$40`, `$41`, and
`$42` remain integrated-only.

`rom_firmware_init()` now prepares the controller-side source image only after
all configured XA firmware assembles successfully. Failed reinitialization
invalidates the previous prepared image, so stale ROM data cannot be streamed.
`memory_controller_init()` only fills the SRAM model with `$A0`; runtime SRAM
transactions continue to use sampled RTL address, select, strobe and DATA
ownership signals. Legacy ROM/MMU tests use an isolated verification fixture
that writes through actual CPU-visible switches, RTL cycles and modeled SRAM
pins. It is not called by production startup or ROM-download acceptance tests.

The direct 256-byte ROM remains the keyboard-triggered diagnostic at this
checkpoint. It does not request the new stream, so a production cold boot from
blank SRAM is not expected until CPLD-FW-0003 is implemented. This checkpoint
does not claim a physical board test or a Quartus fit.

## Revisions and environment

- Source repository: `keroblabs/apple_cpld_emulator`
- Source branch and starting commit: `maxii-single-sram`,
  `c8f5cdbb83f138ff8b77ae1b16194bdc467de3ff`
- Ticket repository branch: `factory-m1-apple-cpld`
- Date: 2026-12-06
- Host and tool versions: [toolchain-versions.txt](logs/toolchain-versions.txt)
- Complete onboard regression output:
  [onboard-regression.log](logs/onboard-regression.log)

The supplied ticket prompt approved ticket revision
`89653a8aa2ad81bb86d8ff50e2a834fad5d3072a`; that Git object was unavailable in
the local ticket repository. The assignment and actual start were recorded
against the locally available ticket branch before source implementation.

Pre-existing owner changes were preserved. In particular,
`rtl_single/spi_iface.v` had a worktree-only change removing asynchronous reset
sensitivity from `spi_reset_sync`; it is not included in this checkpoint. The
initial untracked owner files `docs/sdl_module_code_review_2026-03-14.md`,
`quartus/hardware/`, `quartus/maxii/cpld_top.pin`, and `rtl_uart/` were also
left untouched.

## Verification

| Command | Result |
| --- | --- |
| `cmake -S cmake -B cmake/build` | PASS |
| `cmake --build cmake/build --parallel 4` | PASS; production `apple_cpld` linked |
| `bash emulator/onboard/verification/run_tests.sh` | PASS; complete log linked above |
| `python3 tools/generate_boot_poc.py --check` | PASS; generated direct ROM is 256 bytes including vectors |
| `bash tests/test_remote_maxii_build.sh` | PASS; mock flow only, no real Quartus invocation |
| `bash -n emulator/onboard/verification/run_tests.sh scripts/build-maxii.sh scripts/remote-fit-maxii.sh tests/test_remote_maxii_build.sh` | PASS |
| `git diff --check` | PASS |
| `bash tests/test_mailbox_cdc.sh` | FAIL on the preserved worktree-only `spi_iface.v` reset-sensitivity change; stopped-clock reset assertion |

The mailbox CDC check was repeated against the approved committed RTL source
copied to `/tmp` with:

```sh
git show HEAD:rtl_single/spi_iface.v > /tmp/hw0012-spi_iface-baseline.v
/home/marcio/Tools/verilator/bin/verilator --binary --timing -Wno-TIMESCALEMOD \
  --top-module mailbox_cdc_tb --Mdir /tmp/hw0012-mailbox-baseline-obj \
  /tmp/hw0012-spi_iface-baseline.v tests/mailbox_cdc_tb.v
/tmp/hw0012-mailbox-baseline-obj/Vmailbox_cdc_tb
```

That approved-baseline run passed. The altered owner worktree line is excluded
from the source commit and was not changed.

Key regression results:

- Standalone canonical stream: **13 checks, 0 failures, 57,363 bytes**.
- Production SPI/IOMEM path through the Verilated mailbox: **83 checks, 0
  failures**, including queue saturation, error response, command/header/data
  reset recovery, repeated full streams in both modes, and no SRAM mutation.
- The SPI/IOMEM count above also covers failure to reassemble the current XA
  source after a previous success: the prior image becomes unavailable and the
  command returns a zero-length error instead of streaming stale bytes.
- Existing ROM bus/shared core: **47,081 checks, 0 failures**; integrated and
  desktop strap/core suites each report **16,547 checks, 0 failures**.
- Existing slot-7 CPU/RTL firmware suite: **202 checks, 0 failures**; HDD IOMEM
  suite: **354 checks, 0 failures**.
- Desktop BASIC, external card and Disk II tests: **8**, **7**, and **6 checks**
  respectively, each with **0 failures**.
- Original HDD SHA-256 unchanged:
  `430e096513740a82382082af8216dd3e67369a550e3d555200317b92ebb943b4`.
- Original Disk II SHA-256 unchanged:
  `f5795b63863f8b20be3bd24267d63ff0d22d712043f293d5c8a64e5a4c5015c4`.

## Remaining for the next checkpoint

CPLD-FW-0003 must replace the diagnostic with the W65C02 receiver, exercise a
complete cold boot from poisoned SRAM without the verification fixture, and
produce the final combined verification and fitting evidence. The mock MAX II
script is not a Quartus fit. No physical board or timing qualification is
claimed here.

## Final integration follow-up

The initial HW-0012 checkpoint above is historical: its diagnostic ROM did not
request the stream. The authorized FW-0003 follow-up has now completed the
production W65C02 receiver and jointly verified both integrated and desktop
cold boots from poisoned SRAM through the real controller, SPI/IOMEM RTL, CPU,
MMU and SRAM model. The final implementation, complete regression, and actual
EPM570 fit/STA evidence are recorded in
[`CPLD-FW-0003/README.md`](../CPLD-FW-0003/README.md). The final source revisions
and both tickets' REVIEW status are recorded in their Commits tables. The
EPM570 fit passes, but STA timing requirements are not met and board I/O is
unconstrained; no physical board qualification is claimed.
