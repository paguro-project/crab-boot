# Qt Quick / QML in crab-boot

Experimental: the whole boot drawn in QML (stages with progress, the
menu, the kernel loading, the boot log), rendered by Qt Quick's software
scene graph straight into the iBoot framebuffer. Only Qt Core, Qt Gui,
Qt Qml and Qt Quick are ported, statically linked into the boot image.
It runs on the MacBook Air M1 (j313) up to starting Linux from the
external drive.

## The boot in a Qt build

`main.cpp` still starts everything and owns the sequence: it stops the
watchdogs, sets the framebuffer up and lists the stages of the boot
(`gSteps`, `src/core/bootStep.h`): device tree, USB, keyboard and
trackpad, looking for systems. Only the drawing changes. The built-in
build runs the stages with `ui.h` and opens `menu.h`. A Qt build has no
built-in screens at all (no console, boot screen, menu, logo, icons or
glyph atlases: `CRAB_UI_SOURCES` in `CMakeLists.txt`): `qtFrontendRun`
(`src/qt/qtFrontend.cpp`) enters Qt once and the QML side drives the
stages, the menu and the kernel loading through the host table in
`src/qt/bridge.h`:

| Phase | QML | crab-boot behind it |
| --- | --- | --- |
| boot | `BootScreen.qml`: bar, stage, live detail | `gSteps[i].run`, `progressReport` (USB waits, devices found, the drive) |
| menu | `BootMenu.qml` | the scan (`menuScan`), R: `usbBusRescan` |
| loading | `LoadingScreen.qml`: bar in KiB, then "Starting ..." | `kernelLoad` → `driveLoadKernel` → `linuxLoad`, `menuNotice` |

When the kernel is in RAM, `crabQtRun` returns its index, the MMU goes
off again and `main.cpp` starts it (`kernelStart`: USB stopped,
`linuxStart`). Stages block the event loop, so the front end puts a frame
on the panel before each and on each progress report (`qPaguroPresent`).

The boot code is split by subject; the modules marked * are in the
built-in build only:

| Module | Content |
| --- | --- |
| `src/core/main.cpp` | entry, stages, front ends, kernel start, exceptions |
| `src/core/usbBus.*` | xHCI bring-up, enumeration through hubs, rescan, diagnostics |
| `src/core/drive.*` | the external drive: GPT, kernels on FAT, loading one |
| `src/core/inputs.*` | internal keyboard/trackpad, USB HID keyboard and mouse |
| `src/core/verbose.*` * | the `-v` text console |
| `src/core/diag.*` | the dumps at the top of the log: CPU state, boot arguments, ADT |
| `src/core/notice.*` | the two notice lines under the menu (`menuNotice`), shown by the front end that set itself as the sink |
| `src/core/progress.*` | progress lines from deep inside a stage |

Running crab-boot's drivers inside Qt means running them with the MMU
on: registers stay Device memory, crab-boot's data and the RAM outside
the image and the Qt arena are Normal non-cacheable, so DMA needs no
cache maintenance, but the CPU may reorder ring writes against register
accesses: `dmaWmb`/`dmaRmb` (`mmio.h`) are real barriers now and the
xHCI driver uses them (doorbell, TD hand-over, event reads). A kernel is
never loaded over the image or the arena (`linuxLoad`'s `loadEnd`).

Everything `printf` writes goes to the boot log (`src/core/bootLog.*`,
a 256 KiB ring), whether a console shows it or not; in a Qt build Qt's
own messages join it. The QML screens show it on demand: the **Log**
button at the bottom right (or L) opens `LogView.qml` over any phase,
following new lines while scrolled to the end. `-v` in the boot
arguments opens it from the start, so the stages scroll by live, as in
macOS verbose boot; the log starts with the CPU state, the watchdogs and
the boot arguments.

Without built-in screens, nothing can be drawn when Qt does not come
up or the CPU takes an exception: the panel turns red
(`colorPanicBg`) and the reason, with the registers, goes to the boot
log and to the UART when one is set (`crab-uart-qemu` under QEMU). In
a Qt build `printf` writes there too (`paguro_console_write`).

## Memory and the MMU

crab-boot normally runs with the MMU off: addresses are physical and
every data access is Device memory (no data cache, no unaligned
accesses), which suits its own small C++ code. Qt does not: it renders a
2560x1600 panel in software, runs the QML engine and is compiled with
NEON and unaligned accesses. `qtRuntimeCall` (`src/qt/runtime/`) turns
the MMU on at EL2 for the time Qt runs, with an identity map (virtual =
physical) that only chooses the memory type of each region:

| Region | Type | Why |
| --- | --- | --- |
| image code, the 256 MiB Qt arena at the top of RAM (heap, stack, TLS) | Normal write-back | speed |
| crab-boot's data and the rest of RAM | Normal non-cacheable | the xHCI controller reads and writes it by DMA, so no cache maintenance is needed |
| MMIO (registers, outside RAM) | Device-nGnRE | exact, ordered accesses |

The arena's stack replaces crab-boot's for the call. When the user
picks a kernel, `crabQtRun` returns, the MMU goes off again and the
kernel is entered the way the arm64 boot protocol asks (MMU off, caches
clean).

## Layers

```
 QML (src/qt/ui/*.qml, qrc)                    boot screens, images, fonts
 ───────────────────────────────────────────
 Qt Quick (software adaptation) · Qt Qml (interpreter, no JIT)
 Qt Gui (raster paint engine, FreeType, HarfBuzz, libpng)
 Qt Core (no threads, no processes, no plugins loaded at run time)
 ───────────────────────────────────────────
 QPA "paguro" (src/qt/platform/paguro)          screen, backing store,
                                                event dispatcher, input
 ───────────────────────────────────────────
 POSIX-lite (qt/posix)                         open/read on the qrc only,
                                                clock_gettime, stubs
 picolibc (C library) · libc++ / libc++abi (no exceptions) · compiler-rt builtins
 ───────────────────────────────────────────
 crab-boot core: MMU on (identity map), FP/SIMD on, heap, TLS, C++
 constructors
 crab-boot stages and drivers, called from Qt: USB, drive, keyboard,
 trackpad, kernel loading (bridge.h)
```

## Decisions

- **OS personality.** Qt refuses unknown systems
  (`qsystemdetection.h`). One patch adds `Q_OS_PAGURO` for `__paguro__`;
  everything else goes through the generic `Q_OS_UNIX` paths, the way
  RTEMS or single-threaded WebAssembly do. The toolchain file defines
  `__paguro__`. Missing POSIX calls are supplied by `qt/posix`: most fail
  with `ENOSYS`, which Qt already handles.
- **No threads.** `-no-feature-thread` (the same configuration as
  single-threaded WebAssembly). Qt Quick runs its `basic` render loop on
  the main thread.
- **Software rendering.** No OpenGL/Vulkan/Metal: Qt Quick uses its
  `software` scene graph adaptation, drawing with QPainter into a
  `QImage` backing store in RAM; the platform plugin copies dirty
  rectangles to the framebuffer, converting to its pixel format
  (x2r10g10b10 on the M1 panel).
- **Static, no dynamic loading.** Qt and the `paguro` platform plugin are
  static libraries linked into `crab-boot.elf` (`Q_IMPORT_PLUGIN`).
- **Event loop.** The plugin supplies its own `QAbstractEventDispatcher`:
  timers on `CNTPCT_EL0`, input polled from the crab-boot drivers
  (`InputQueue`) and fed to `QWindowSystemInterface`; `wfe` while idle.
- **Runtime prerequisites in crab-boot.** Qt is ordinary C++: it needs
  normal cacheable memory (unaligned accesses, NEON), a heap,
  `.init_array` and thread-local storage (one static block,
  `tpidr_el0`); no exceptions or unwind tables (see "Size"). That means turning the MMU on at EL2 (see
  "Memory and the MMU") and moving the image to `-mcmodel=small`: iBoot
  loads it 16 KiB aligned (observed: `0x804908000`), which `adrp`
  requires.
- **Size.** iBoot loaded and verified a 128 MiB image on the M1
  (docs/STORAGE.md), but every MiB is read from USB at each boot: the
  build is cut down to what the boot screens use (see "Size").

## Size

The Qt image is 12.2 MB (it was 22.1 MB). Where the rest went:

| Cut | Saved | Where |
| --- | --- | --- |
| Time zones and their localized names, extra calendars | ~3.9 MiB | `qt/features.cmake` |
| Packed relative relocations (RELR) instead of RELA: 49k relocations in 9 KiB | ~1.3 MiB | `--pack-dyn-relocs=relr`; `start.S` decodes `.relr.dyn` |
| Fonts cut down to Latin-1, Latin Extended-A, punctuation, arrows (box drawing too in Fira Code) | ~1.1 MiB | `pyftsubset` at build time, `src/qt/CMakeLists.txt` |
| RHI scene graph shaders (the software adaptation never loads them) | ~0.5 MiB | `qt/patches/qtdeclarative/0002-*`, stub in `qpaguro.cpp` |
| Accessibility, PDF, QPicture, QMovie, Markdown/ODF, MIME, proxy models, undo, gestures, input methods, validators, image formats other than PNG; ListModel, TableView/TreeView, GridView, Flipable, AnimatedImage, Dialogs | ~0.6 MiB | `qt/features.cmake` |
| `-Oz`, no `-ftrivial-auto-var-init=pattern`, no libc++ hardening | ~0.3 MiB | `qt/features.cmake` |
| libc++abi's demangler (terminate prints the mangled name) | 128 KiB | `LIBCXXABI_NON_DEMANGLING_TERMINATE` in `qt/build.sh` |
| The built-in screens: console, boot screen, menu, `-v` console, logo, icons, glyph atlases | ~1.0 MB | `CRAB_UI_SOURCES` in `CMakeLists.txt` |
| C++ exceptions: no landing pads, unwind tables, `.gcc_except_table` or libunwind | ~0.5 MB | `-fno-exceptions -fno-unwind-tables` everywhere, `qt/patches/qtbase/0003-*`, libc++/libc++abi without exceptions |

Kept because Qt needs it: PCRE2 (QRegularExpression is mandatory),
CBOR streams and QSaveFile (`removed_api.cpp`), the HTML parser and CSS
(Qt Quick's `StyledText`), XML streams and the command line parser
(qtdeclarative's tools), the table and object models (DelegateModel,
QuickTemplates2). Quick Controls are built but never linked.
Accessibility is off, so the QML files carry no `Accessible` properties.

What remains, largest first: Qt Qml (2.4 MiB, the engine, its compiler
and the type registrations), Qt Quick (2.2 MiB), Qt Core (2.0 MiB:
QString, QLocale data), Qt Gui (1.9 MiB: raster engine, text layout),
HarfBuzz and FreeType (~0.9 MiB), PNG/fonts resources (~0.4 MiB).

No exceptions: Qt builds every module but Core with `-fno-exceptions`
already; Core's own uses go through `QT_TRY`/`QT_CATCH`, which compile
to plain code without them, and QException/QFuture are off (`future`).
A failed allocation or a libc++ error ends in `abort()` instead of a
throw. The linker script discards `.eh_frame` and `.gcc_except_table`,
so an object still built with exceptions fails to link (`_Unwind_Resume`,
`__gxx_personality_v0` undefined) instead of slipping in.

## Updating Qt

Everything version-specific is in `qt/`:

| Path | Content |
| --- | --- |
| `qt/versions.env` | Qt, picolibc and LLVM runtime versions and their download URLs |
| `qt/patches/<module>/*.patch` | the few changes to Qt itself, applied in order with `patch -p1`: `Q_OS_PAGURO`, no RHI shaders, Core without exceptions |
| `qt/overlay/<module>/` | new files copied into the Qt tree (the `paguro-clang` mkspec) |
| `qt/features.cmake` | the configure feature list |
| `qt/toolchain-paguro.cmake` | CMake toolchain for the sysroot and the Qt build |

To move to another Qt release: change `QT_VERSION` in `qt/versions.env`,
run `qt/build.sh fetch qt`, and fix the patches that no longer apply
(`qt/build.sh fetch` stops at the first one). The platform plugin uses
Qt's private QPA API (`QPlatformIntegration`, `QWindowSystemInterface`),
which changes rarely, but may need small adjustments.

## Building

```sh
qt/build.sh all          # fetch, sysroot (picolibc, libc++, posix),
                         # qtbase, qtdeclarative -> build-qt/
cmake --preset qt        # crab-boot with CRAB_QT=ON -> build-qtui/
cmake --build --preset qt
```

`qt/build.sh` also installs fonttools next to meson for the font
subsets. `FRESH=1 qt/build.sh qtbase` reconfigures a module from scratch. Only
the host `qtshadertools` tools are needed (the software scene graph has
no shaders), so the target build covers qtbase and qtdeclarative.

QEMU (`--qt` loads the image 16 KiB aligned, turns on the PL011 for
the Qt log and saves it as `<out>-serial.log`):

```sh
python3 -I tests/qemu/run.py --qt --image build-qtui/crab-boot.bin \
    --wait 25 --out build-qtui/qemu-qt.png
python3 -I tests/qemu/run.py --qt --menu-test --boot-wait 25 \
    --image build-qtui/crab-boot.bin --out build-qtui/qemu-qtm.png
python3 -I tests/qemu/run.py --qt --boot-test --boot-wait 25 \
    --image build-qtui/crab-boot.bin --out build-qtui/qemu-qtk.png
python3 -I tests/qemu/run.py --qt --log-test --boot-wait 25 \
    --image build-qtui/crab-boot.bin --out build-qtui/qemu-qtl.png
```

To try it by hand in a QEMU window (`--gui` shows the panel through
QEMU's ramfb, `--interactive` keeps QEMU running until Ctrl-C; click the
window to give it the USB keyboard and mouse):

```sh
python3 -I tests/qemu/run.py --qt --gui --interactive \
    --image build-qtui/crab-boot.bin
```

Add `--boot-test` for a real kernel on the test drive (`--kernel` picks
the Image), `--args "-v"` to open the boot log from the start,
`--args crab-menu-demo` for demo entries, `--bls` or `--no-drive` for
other drives. The serial log is saved as `<out>-serial.log` on exit.
QEMU's ramfb has no 10-bit format, so with it the panel is x8r8g8b8
instead of the M1's x2r10g10b10.

The menu test's `activated` step expects the native menu's
"click chooses, click again starts"; in QML hover chooses and a click
starts, so that last comparison fails by design.

The host tools (moc, rcc, qmlcachegen, qsb) come from a host Qt of the
same version: `QT_HOST_PATH` (default `/opt/Qt/<version>/macos`).

## Status

| Step | Description | Status |
| --- | --- | --- |
| Q0 | Sysroot: picolibc, compiler-rt builtins, libc++/libc++abi (no exceptions) for aarch64-none-elf | done |
| Q1 | crab-boot runtime: MMU, FP/SIMD, heap, TLS, constructors, small code model | M1 |
| Q2 | qtbase (Core, Gui) cross-built with the `paguro-clang` mkspec | done |
| Q3 | qtdeclarative (Qml, Quick) cross-built | done |
| Q4 | QPA `paguro`: screen + backing store on the framebuffer, event dispatcher | M1 |
| Q5 | Input: keyboard, trackpad and USB mouse into Qt | M1 (keyboard, trackpad); the USB mouse works in QEMU but not yet on the M1 (also not in the built-in menu) |
| Q6 | Boot menu in QML, linked into crab-boot, QEMU test | M1 |
| Q7 | Whole boot in QML: stages with progress, menu, kernel loading | M1 (Linux boots from the external drive) |
| Q8 | Boot log in QML (Log button, L, `-v`) | M1 |
| Q9 | Lean image: size cuts, QML screens only, no C++ exceptions (12.2 MB) | M1 (b38) |

"QEMU" means it works under `tests/qemu/run.py --qt`, not yet on the
machine; "M1" that it ran on the MacBook Air (build b37, before the
size cuts). The image is 12.2 MB (Qt Core/Gui/Qml/Quick, fonts, assets;
see "Size").

Known gaps: crab-boot's own printf/memcpy family take precedence over
picolibc's in the link (no float formatting through them); picolibc
only has the "C" locale, so Qt warns that it is not UTF-8 (harmless:
Qt 6 decodes local 8-bit text as UTF-8); `poll()` idles by polling the
input hooks, without WFI.
