# Hosted Linux fibers

The Linux port uses `ucontext` on the calling OS thread. Switching is
**cooperative only**: call `fiber_yield()` periodically. Blocking fiber sync
operations also switch; blocking OS calls stall all fibers on that thread.
The host timer supplies timestamps, not scheduler interrupts. The logical
IRQ mask defers pending switches until the mask is restored; it does not
mask POSIX signals or synchronize multiple OS threads.

From the repository root, configure the application project to build and run
the hosted regression test. Use a fresh build directory if you previously
configured from the board directory.

```sh
cmake -S applications/console_test/cmake -B build-host \
  -DTIMA_TARGET=host_linux -DBUILD_TESTING=ON
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

The build uses libc's `<ucontext.h>` by default (no extra package on glibc).
Set `-DFIBER_USE_LIBUCONTEXT=ON` to use an installed `libucontext` instead.
That option requires the library and headers at configure time.

For another hosted application, include the [board fragment](../cmake/board.cmake)
from the application's CMake project and call `board_configure_target()` on
its executable. The application adds the shared fiber sources and defines
`USE_FIBER`. Call `system_Startup()` to run registered startup callbacks
and initialize the scheduler. If you use only the port and runtime without
system startup, call `fiber_runtime_init()` once yourself.

`fiber_create(fn, arg, 0)` uses a 64 KiB stack and an inaccessible guard
page below it. A static stack uses caller storage, must be 16-byte aligned,
and must have at least `FIBER_MIN_STACK` bytes (16 KiB by default); it has
no guard page. Both kinds include space for the saved context.

The board supplies `/dev/tty3` (standard output), `/dev/timer0`
(monotonic milliseconds) and `/dev/timer1` (monotonic microseconds).
No disk is registered by default. The console test application adds MAL
when a disk image is requested. To enable `/flash`, set
`-DTIMA_HOST_DISK_IMAGE=/path/to/existing.img` for an existing raw image of
at least 16 MiB. Only the leading 32,768 sectors are exposed; the backend
does not create or resize the file. Call `MAL_Init()` before transferring data.
