# VGA interface

Source: daughter sheet 1 J7 and RN1–RN11. Passive resistor DAC. Per-bit resistance inferred from series/parallel network; verify colour ramp and voltage into 75 ohm monitor.

| Colour | MSB to LSB daughter nets | Effective resistance MSB to LSB |
| --- | --- | --- |
| Red | J3_IO57,56,59,58,60 | 500,1000,2000,4000,8000 ohm |
| Green | J3_IO51,50,53,52,54,55 | 500,1000,2000,4000,8000,16000 ohm |
| Blue | J3_IO46,45,48,47,49 | 500,1000,2000,4000,8000 ohm |

HSYNC J3_IO44 via 100R to VGA pin 13; VSYNC J3_IO43 via 100R to pin 14. RGB pins 1/2/3. Sync and colour ground per drawing; no DDC interface shown. Output black in blanking and reset. Start with known 640×480 timing, exact pixel clock/porches and polarities verified in imported RTL. Preserve Apple IIe video memory semantics, MAIN/AUX and 40/80 column, lores/hires/DHGR. Line buffers and arbitration must prevent SDRAM refresh or CPU starvation from corrupting video. Colour palette/NTSC artifact rendering are future implementation choices. Test monotonic ramps, sync frequency, blanking and pixel patterns independently.
