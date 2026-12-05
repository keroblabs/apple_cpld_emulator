# Single-SRAM mailbox CDC contract

The SPI serializer remains clocked by external SCLK. Three single-entry
mailboxes use independently owned request/acknowledgement toggles. Each
remote toggle passes through two destination-clock registers; only stage two
feeds the local XOR and guards. CPU-side synchronization uses falling PHI_0
so validity is stable from the rising read capture through falling acknowledgement.
Payload is written with its request and held until acknowledgement returns.
Empty CPU RX reads return zero; empty selector-0 reads return FF and do not
acknowledge a later request. Keyboard retains the last valid key after clear.
CPU writes while full and SPI writes while full do not overwrite the payload.
A producer must obey the pending protocol; a rejected write is not queued.

## Master wire contract (changed)
Before every frame issue **five rising SCLK edges with CS high**, ending with
SCLK low. The first two allow SPI reset release even after stopped-clock reset,
the next two sample CPU toggles, and the fifth loads the status shifter.
Assert CS and transfer the existing five selector/status bits and eight data
bits (13 rising edges); the optional legacy trailing edge remains supported.
Status describes the snapshot at the last CS-high edge. Poll before consuming
Apple data; poll until pending clears before sending another byte/key.
A selector-0 read loads its byte on edge five only if the frame advertised
pending and the local mailbox remains valid, then acknowledges
that specific transfer at edge thirteen. Reset invalidates in-flight frames;
hold board reset for CPU-domain reset edges and restart the master queue.
Do not send frames during reset. Pico firmware must adopt the five-clock
preamble before using this RTL. The emulator master uses the same wire protocol.

## Verification and remaining work
Run bash tests/test_mailbox_cdc.sh and the onboard integration regression.
This is a mailbox-only change; paddle/button CDC remains separate.
Bundled-data path delays must be constrained/verified relative to the
synchronized control settling interval, and synchronizer placement/MTBF
must be checked in Quartus. No blanket asynchronous-clock exceptions added.
External pin timing and physical reset release qualification remain board
sign-off items. CPU reset follows the existing free-running PHI_0 reset contract.
