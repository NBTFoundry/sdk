<!-- SPDX-License-Identifier: MPL-2.0 -->
# Applications without the QNX SDP

An NBT application can be built with open-source tools only — Clang, picolibc, libc++ and this SDK — with no QNX SDP file. On the head unit, `nbt-runner` runs it. The runner is the only application-side program linked with QNX libraries, and it ships with NBT Manager.

## The two kinds of payload

| | Module (mode A) | Guest (mode B) |
|---|---|---|
| For | applications that aren't GPL/LGPL | GPL/LGPL applications |
| Is | an ARM shared object: no imports, one export (`nbt_module_v1`) | a static ARM executable: no QNX code in it |
| Runs | inside the runner's process, loaded with `dlopen` (EntryNav2: by the runner itself, `runner/module_elf.c`) | as the runner's child process |
| Host calls | direct function calls through `nbt_host_v1` | kernel calls for threads, memory and time; messages to the runner for the rest |
| GL | `gl*` jumps straight into the driver (a generated table) | `gl*` calls become a command stream in shared memory, run by the runner |
| Audio | the runner's playback thread calls the app's render function | a guest thread fills a ring in shared memory; the runner's playback thread drains it |

The QNX licence forbids linking QNX code with GPL code, and statically linking it with LGPL code. A guest keeps GPL code in its own process, and that process contains no QNX code. `tools/check_module.py --map` enforces this: it rejects a module that links a GPL or LGPL input.

Both kinds use the same source code and the same SDK classes (`Lifecycle`, `VideoEgl`, `AudioPcm`, the bridge readers, the front end and libretro host). Only the link step differs.

## Building an application

Include `nbt-sdk.mk` as today, compile with the module toolchain, then link with one of two macros. Each macro links the payload, writes a link map and runs `tools/check_module.py` on the result, including the licence gate. Its third argument is the SPDX licence of the application's own objects:

```make
include $(NBT_SDK_DIR)/nbt-sdk.mk

$(OBJ)/mod/%.o: %.cpp | nbt-sdk-mod
	$(NBT_MOD_CXX) $(NBT_MOD_CXXFLAGS) -O2 -std=c++11 $(APP_INC) -c $< -o $@

app.so: $(OBJS) $(NBT_SDK_MOD_DEPS)          # a module
	$(call nbt_module_link,$@,$(OBJS),MPL-2.0)

app.guest: $(OBJS) $(NBT_SDK_MOD_DEPS)       # a guest
	$(call nbt_guest_link,$@,$(OBJS),GPL-2.0-or-later)
```

The payload itself is the package's executable: NBT Manager releases carry `nbt-runner` (bridge 1.7, capability `runner`) and start it for any payload with the NBT ABI note. The package declares it in its `release/package.args`:

```
--bridge
1.7
--bridge-uses
runner,controller
```

`runner` is always in `--bridge-uses`, never optional: a manager without the runner refuses the package instead of failing at its first start. The manager's `tools/package.py` requires the declaration exactly when the payload has the note. A signed release of such an application builds on a plain runner with this toolchain only (the manager's `app-release.yml` by default): nothing from the QNX SDP, no private build image.

For a manager before bridge 1.7, `$(NBT_SDK_BUNDLE) app.so app-bundle` appends the payload to a copy of `nbt-runner`, giving one ordinary executable (it needs the SDP to build the runner).

Worked examples: the `module` and `guest` targets of the NBTFoundry application repositories.

Requirements: GNU make 4.3 or newer, Python 3, and the NBT toolchain (NBTFoundry/toolchains) for Linux x86-64, macOS arm64 or Windows x86-64 (MSYS2 make). The toolchain is Clang and LLD plus the runtime every payload links: picolibc, compiler-rt and libc++, and the C library headers that `module/runtime` implements.
- `make toolchain` installs the release this SDK is pinned to (`NBT_TOOLCHAIN_VERSION` in `module/flags.mk`) in `sdk/toolchain/`, where every application finds it. It checks the download against the SHA-256 the SDK pins (`module/toolchain.sha256`).
- Or unpack a release anywhere and set `NBT_TOOLCHAIN` to its directory.

<a id="the-original-nbt-x86"></a>

### The NBT (x86)

The same sources build for the NBT's Intel Atom with `QNX_CPU=x86`: an i386 module or guest, checked the same way (`tools/check_module.py --cpu x86`), packaged with `platform=qnx6.5-x86`. Use one build folder per CPU.
- Toolchain 1.4.0 or newer (its `i686-nbt` runtime). Run `make toolchain` in the SDK to install the pinned release for both CPUs.
- The GPU has no GLSL compiler. `VideoEgl::cpu_only()` is true: draw on the CPU and show each frame with `present_pixels()` (the runner's host ABI `video_present`; a guest's frame goes through the arena), or with `ui::Window::present_over()` when the UI kit's pages go over it. The runner gives a module or guest no GL entry point there: a GL call stops it. The UI kit, the front end and the libretro host take their CPU paths by themselves, so a libretro core needs only the x86 build.
- `make vm-cpu QNX_CPU=x86`: each CPU-drawn screen of `tests/cpu_app.cpp` and the libretro host, as a module and a guest, must give the desktop's frames (`tests/cpu_frames.txt`, `tests/test_cpu.py`).
- No NEON: the SDK and LVGL take their portable paths. Code may use SSE up to SSSE3 (`-march=bonnell`, in `NBT_MOD_ARCH`); `char` is unsigned, as on ARM.
- `make vm-test QNX_CPU=x86` runs the probes in the x86 VM.

#### Offline shader containers

`tools/nvuc.py` packs the original NBT's per-stage NVuc variant with target `0x00500006`. Use it on the development host to unpack a local shader and rebuild it, or to package section data produced by an offline assembler and linker:

```sh
python3 tools/nvuc.py unpack local-vertex.shd vertex-sections
python3 tools/nvuc.py pack vertex-sections/shader.json vertex-rebuilt.shd
```

The manifest has a `stage` of `vertex` or `fragment` and a `sections` array in table order. Each section has an integer `type` and a `file` path relative to the manifest. Omit `file` for an empty section. Type `1` carries the shader instructions. `words` holds the five extra section table words and defaults to five zeros. An optional `payload_order` lists the nonempty section types in physical file order. The writer defaults to table order and calculates all section offsets, alignment padding and the total size.

Unpacking records each section's `size` and `offset` as guards. This allows byte-for-byte reconstruction and same-size code edits with the same shader interface. For newly authored shaders, supply the section payloads and table words for the chosen GPU and shader interface. Metadata can contain absolute file offsets and register assignments, so changing layout or shader inputs requires regenerating the affected metadata. Verify newly generated shaders by loading the pair, linking, and drawing on an isolated bench. The SDK's x86 app runner currently uses the CPU pixel presentation path described above.

<a id="entrynav2"></a>

### EntryNav2 (Linux, ARM)

NBT Manager has an EntryNav2 beta starting with [0.54.0](https://github.com/NBTFoundry/manager/releases/tag/v0.54.0). Use the `nbt-manager-<version>-entrynav2.nbtr` package for `linux3.12-armv7hf` from the [NBTFoundry catalog](https://nbtfoundry.github.io/catalog.json). The same ARM app payload can run on NBT EVO and EntryNav2:
- A module runs unchanged, also one already published. The unit's programs pass floats in FPU registers and payloads don't: the host ABI and the GL functions are declared `NBT_HOST_CALL`, and `gl_softfp.c` (generated) passes floats on to the unit's driver.
- A guest needs one rebuild with this SDK. It carries both kernels' calls (`guest/qnx.c`, `guest/linux.c`) and takes the one the runner names: `NBT_GUEST_CHANNEL` (QNX) or `NBT_GUEST_SOCKET` (Linux). A second note in the file (`NBT_SYSTEM_*`, `include/nbt/app/payload.h`) lists the systems it knows; without it the runner on Linux says `made before this head unit was supported: update the application`.
- `make linux-runner` builds the runner with the NBT toolchain's Linux target (no SDK or firmware file of the unit): `build/nbt-runner-linux`. Toolchain 1.6.0 or newer.
- The runner opens the window on the unit's Wayland compositor and gives it to its LayerManager under `NBT_SURFACE`; its mixer plays on the ALSA name `entertainment`.
- `make linux-vm-test LINUX_VM=<command>` runs the probes in a Linux VM with the unit's libraries. The command takes `-c COMMAND`, `-x EXPECTED`, `-n REFUSED` and files, as `tools/qnx65-vm/run.sh` does.

Payloads statically contain picolibc, whose BSD-style licences require shipping its notices with them: `share/licenses/picolibc/` in the toolchain. The SDK's own code is MPL-2.0: say where its source is.

What a module or guest cannot do:
- start processes: `fork`, `exec*` and `system` fail with `ENOSYS`;
- wait on anything but bridge input, or be interrupted in a wait: `poll` waits its whole timeout and returns early only for a datagram on a bridge descriptor (the controller, a pad, touch, diagnostics, the head-up display), looked for every 10 ms (2 ms with diagnostics) and reported in `revents`; files are never reported, and no signal ends it (`module/runtime/sys_poll.c` says what callers may rely on);
- load libraries;
- open files outside the application's data folder. The files folder and the package's assets folder (`NBT_ASSETS_DIR`, with a runner of NBT Manager 0.20.1 and later) are readable, and so are the car-data values the manager publishes for it (`nbt::app::CarData`, with a runner of NBT Manager after 0.5.3);
- map files or map at a fixed address: `mmap` takes only anonymous mappings (`MAP_FIXED` fails with `EINVAL`, a file with `ENODEV`) and ignores an address hint.

The C library still declares these functions, so portable code links (`module/runtime/sys_none.c`).

Through the runner, a module or guest has the phone page (`nbt::app::Companion`: NBT Manager 0.8.0 or later, bridge 1.11), diagnostics (`nbt::app::Diag`) and the head-up display (`nbt::app::Hud`), both with bridge 1.26. An older runner has neither: `init()` returns false.

JIT compilers work as on Linux (`module/runtime/mman.c`, toolchain 1.1.0 or newer): anonymous `mmap` (pages committed on first use, zeroed), `munmap`, `mprotect` with `PROT_EXEC` (writable and executable at once, or one after the other; static memory too), and `__builtin___clear_cache` before running written code. `msync` (toolchain 1.5.0) checks its arguments and succeeds: there is no file to write back.

Portable code's probes get plain answers (toolchain 1.1.0 or newer): thread scheduling attributes are accepted and unused, as POSIX has it under `PTHREAD_INHERIT_SCHED` (`PTHREAD_EXPLICIT_SCHED` fails with `ENOTSUP`); `getauxval(AT_HWCAP)` and `AT_HWCAP2` report no optional CPU feature (`<asm/hwcap.h>` has the bits), so code takes its baseline paths: no NEON.

## Ordinary QNX programs without the SDP

Some applications must stay native QNX programs: a daemon that loads the car's
own libraries, serves a resource manager or talks to iDrive's servers by
message passing cannot be a module or a guest. The NBT toolchain (1.2.0 or
newer) builds those too, without the QNX SDP: its QNX 6.5 target
(`armv7a-nbt/qnx`) has headers for the car's C library and QNX's interfaces,
`crt1.o`, link stubs of the car's shared libraries and libc++ with exceptions.
The program is an ordinary QNX executable that links the car's `libc.so.3`,
`libsocket`, `libscreen` and others when it starts, as a program built with
the SDP does; nothing of QNX is in it.

`module/flags.mk` (through `nbt-sdk.mk`) gives the compilers, flags and a
link macro; the SDK's own QNX libraries (`libs-qnx`) are built this way:

```make
include $(NBT_SDK_DIR)/nbt-sdk.mk

$(OBJ)/qnx/%.o: %.cpp
	$(NBT_QNX_CXX) $(NBT_QNX_CXXFLAGS) $(NBT_QNX_SDK_INC) -O2 -std=c++11 -c $< -o $@

app-qnx: $(QNX_OBJS) $(NBT_SDK_QNX_LIBS)
	$(call nbt_qnx_link,$@,$(QNX_OBJS) $(NBT_SDK_QNX_LIBS),$(NBT_SDK_QNX_LDLIBS))
```

Such an application declares no `runner` capability; its signed release
builds on a plain runner like a module's. `make qnx-check` checks that its
imports exist on the car (QNX 6.5.0 SP1). Worked example: nf-android-auto
(its adapter and NBT-AAD's daemon).

Only `nbt-runner` itself is still built with the SDP (`QNX_ENV`): it ships
with NBT Manager.

## The runner

`make nbt-runner` builds it with the QNX SDP (`QNX_ENV`, `QNX_SCREEN_LIBDIR`; `QNX_CPU=x86` for the NBT, into `build/x86`). NBT Manager builds it from the SDK commit its `sdk.ref` names and ships it in its signed release (the `NBTRLS3` component `runner`, staged beside the manager's worker). It is an ordinary NBT application: it takes the manager's bridge descriptors, then runs the payload named by `--nbt-payload PATH`, which the manager passes for an installed payload with the note. With no `--nbt-payload`, it runs a payload appended to its own executable (a bundle), copied to the data folder (or `/dev/shmem`). Before running anything, it checks the payload's `.note.nbt` (ABI major and minor, module or guest): another major or a newer minor stops it with `needs runtime X.Y; this runner has A.B`, so an install's health check fails cleanly.

## Testing without a head unit

`make test` runs the guest GL stream on the desktop's own driver (`tests/gl_loopback.cpp`, Mesa through surfaceless EGL): the front end draws the same scene with direct GL calls, then through the guest's encoders and the runner's decoders, and both must give the same pixels with no GL error. It needs no QNX file; without Mesa's EGL it says SKIPPED.

`make vm-test QNX_ENV=… QNX_SCREEN_LIBDIR=…` boots QNX 6.5.0 SP1 for ARMv7 under QEMU (`tools/qnx65-vm/run.sh`) and checks:
- C and C++ in both modes, plus crash and hang detection;
- the lifecycle and settings through `nbt-runner`;
- the guest GL stream and audio ring against direct calls, using the runner's recording fakes (`NBT_RUNNER_FAKE_GL=1`, `NBT_RUNNER_FAKE_AUDIO=1`).

`make vm-ui` runs the UI kit's test application as a module and a guest in the same VM: every page in each theme and language, its pixel digests equal to the desktop's (NEON blending included).

Set `NBT_MOD_ALIGN_CHECK=1` on a guest or module test build to trap misaligned
C and C++ accesses. Run `make vm-test NBT_MOD_ALIGN_CHECK=1` with the QNX
settings above to check a safe copy from an unaligned address and confirm
that a typed access to the same address traps. A handwritten ARM load checks
that the VM still reports a hardware alignment fault. The check uses the
aligned runtime. Each application needs representative inputs to exercise
its own assembly and volatile accesses.

The VM has no GPU or sound card. Its kernel mishandles a thread's first FPU instruction in Thumb state, and on the car Thumb code in a guest died with SIGILL where ARM code runs (picolibc's Thumb `strcmp`). So modules, guests and the runner's own code are built in ARM state, the module runtime replaces picolibc's three Thumb functions (`strlen`, `strcmp`, `memchr`) and `tools/check_module.py` refuses any Thumb code. The VM loads guests from its boot image, not from a disk file, and did not show the car's fault.

## The car session

The car session answers what the VM can't. Its packages are payloads run by the manager's runner (or bundles, `tools/nbt_bundle.py`, on a manager before bridge 1.7):
- `car-probe.so`, run with `NBT_RUNNER_BENCH=1`:
  - GL frame times (p50/p99);
  - a 10 s tone;
  - `memcpy`, `memset` and `malloc` speed against the car's `libc.so.3`;
  - whether NEON registers d16–d31 survive context switches.
- `make NBT_MOD_UNALIGNED=1 BUILD_DIR=build/unaligned car-probe`: the same probe allowing unaligned accesses. If it runs, unaligned access is allowed on the car, and picolibc's faster ARMv7-A `memcpy` becomes usable.
- an emulator built as a module: frame time and CPU against its SDP build on the same content.
- a GPL GL game as a guest: the GL stream on the real driver.

## Compatibility

Applications and the runner are built and shipped apart: a payload keeps working across manager updates.
- **Host ABI** (`include/nbt/host_abi.h`):
  - The payload's `.note.nbt` records the ABI it was built for. The runner refuses another major, or a newer minor.
  - Minor versions only append members to `nbt_host_v1`. Code checks a member newer than v1.0 with `NBT_HOST_HAS(host, member)` before calling it (`NBT_HAS(member)` inside the module runtime).
- **Guest protocol** (`include/nbt/guest_proto.h`):
  - Covers the messages, the shared arena and the GL stream. Ops, arena words and GL commands are only ever added; an unknown op answers `-NBT_ENOSYS`.
  - A guest names what it follows in the arena's `NBT_ARENA_GUEST_CAPS_WORD`. With `NBT_GUEST_CAP_AUDIO_TARGET` the runner sets how many frames the guest keeps in the audio ring (two of its fragments, more once the ring ran empty); an older guest keeps twice the fragment it was told.
  - A change an older guest couldn't follow raises `NBT_GUEST_PROTO_VERSION`. The runner writes its version into the arena, and the guest refuses to start under an older runner.
- **GL stream ids** come from OpenGL ES 2.0 sorted by name (`tools/glregistry.py`). That set is frozen, so an id never changes.

## Not done yet

- **Guest GL limits:**
  - one GL thread;
  - `glGetUniform*v` is not streamed;
  - an indexed draw from a bound element buffer must take all its vertex data from buffers.
- **Default the car session decides:** unaligned access.
- **NEON** works in the car (`-mfpu=neon` for the code that uses it). Its loads and stores fault at an address that is not a multiple of the element size, as in the VM. The SDK uses it in `frontend/pixel_convert.cpp`.
