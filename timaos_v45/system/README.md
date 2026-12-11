# System services

The system, device and heap modules use the same Allman,
four-space style as the [framework](../framework/README.md).

The toolchain is GCC: Linux for hosted builds and Arm GCC for STM32F446 and
STM32H750. macOS with GCC is unverified. RP2350B is a future target; MSVC is
not supported.

- System startup uses either the `USE_SECTIONS` linker registry or GCC
  constructors on hosted builds. It expects one startup call from the main context. Define
  `USE_FIBER` for fiber builds; registered process callbacks dispatch only on
  the main fiber and recursive dispatch is suppressed. Link exactly one
  provider of `system_heap` and `system_heap_size`: the [host storage file](../boards/host_linux/library/system_heap.c),
  the [STM32H7 storage file](../boards/stm32h7/library/system_heap.c), or the
  existing [STM32F446 CPU driver](../boards/stm32f446/library/cpu_driver.c).
  Startup does not allocate fallback storage.
- Heap allocations are zeroed and fundamentally aligned. Invalid or
  repeated frees do not modify the heap. `USE_FIBER` selects nestable
  fiber critical sections; polling builds use the platform IRQ hooks.
  Error and debug callbacks must not block, yield, or mutate the heap.
- Devices use names such as `/dev/tty12` for indexed drivers and
  `/dev/socket?192.168.1.2:1200` for parameterized drivers. A handle opened
  with `device_open_ex()` uses caller storage; `device_close()` frees only
  heap-owned handles. Serialize operations on the same handle or driver.
- Standard, custom API and mass-storage drivers register with the kernel.
  Storage drivers include [system.h](system.h) and register with
  `DECLARE_STORAGE_DEVICE_SECTION`. Callers use `system_Get_Storage_Driver()`
  directly or through the optional [MAL service](../interface/mass_mal.h).

## Host regression tests

From the repository root. This integration test explicitly links the optional
[mass-storage service](../interface/README.md) to exercise registered storage drivers:

```sh
gcc -std=c11 -Wall -Wextra -Werror -Isystem -Iinterface \
  system/system.c system/device.c system/heap.c interface/mass_mal.c \
  boards/host_linux/library/system_heap.c \
  system/tests/system_test.c -o /tmp/tima-system-test
/tmp/tima-system-test
```

For the linker registry, add `-DUSE_SECTIONS -Wl,-T,system/tests/sections.ld`.
For fiber, add `-DUSE_FIBER -Ifiber` and compile
`fiber/fiber.c` and `fiber/fiber_sync.c` too. This uses host IRQ hooks to test
mask restoration, not real exception entry.
Add `-DMAL_ENABLE_SECTOR_CACHE=0` to verify uncached I/O.
