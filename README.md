<!-- SPDX-License-Identifier: MPL-2.0 -->
<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/logo-dark.svg">
    <img src="docs/assets/logo-light.svg" alt="NBTFoundry" height="44">
  </picture>
</p>

<h1 align="center">NBT App SDK</h1>

> **Warning: installing or modifying this software can brick your head unit. Recovery may require professional service or replacement, at your expense. Provided AS IS; use at your own risk, subject to applicable law.** [Read the risk and liability disclaimer](DISCLAIMER.md).

<p align="center">
  <b>Write an application for the iDrive screen</b><br>
  in plain C++11; build it for the head unit and for a Linux desktop.
</p>

The C++ SDK for applications that run under NBT Manager on BMW NBT Evo
(iDrive 6) and the original NBT (beta). It provides the application's side
of the bridge (launch, readiness, heartbeats, status, live settings and
signals), iDrive controller and gamepad input, audio routing and logging.
Applications use OpenGL ES 2 on Evo and CPU-rendered frames on the original
NBT. The same code builds for the head unit (QNX 6.5, ARMv7 or x86) and for
a Linux desktop with X11.

**Building for the original NBT**

Follow the
[x86 instructions](docs/native-apps.md#the-original-nbt-x86).
Use a separate build directory and package for each head unit.

Part of [NBTFoundry](https://github.com/NBTFoundry):
[manager](https://github.com/NBTFoundry/manager) (runs the applications) ·
[nf-doom](https://github.com/NBTFoundry/nf-doom) (an application on this SDK) ·
[mobile-app](https://github.com/NBTFoundry/mobile-app) (phone app) ·
[installer](https://github.com/NBTFoundry/installer) (desktop installer)

Not affiliated with or endorsed by BMW AG or BlackBerry Limited. BMW, iDrive and
NBT are trademarks of BMW AG; QNX is a trademark of BlackBerry Limited.

## Contents

```mermaid
flowchart LR
  APP["Your application"] --> MIXER["libnbt-audio-mixer<br/>AudioMixer"]
  APP --> SDK["libnbt-sdk<br/>Lifecycle · Settings · Log<br/>VideoEgl · AudioPcm · AudioRoute<br/>InputMixer · BackGesture<br/>controller &amp; gamepad readers"]
  APP --> GLES2["libnbt-gles2<br/>GL1 → GLES2 shim"]
  APP --> UI["libnbt-ui<br/>pages · dialogs · themes<br/>texts · fonts (LVGL 9)"]
  MIXER --> SDK
  UI --> SDK
  SDK <-->|"ready · heartbeat · status<br/>settings · input"| MGR["NBT Manager"]
```

| Library | What it gives an application |
| --- | --- |
| `libnbt-sdk` | `Lifecycle` (bridge), `Settings`, log and crash lines, `VideoEgl`, `AudioPcm` and `AudioRoute`, the controller and gamepad readers, `InputMixer`, `BackGesture` |
| `libnbt-audio-mixer` | `AudioMixer`: 16 sample channels over a music renderer |
| `libnbt-gles2` | A GL1-to-GLES2 shim for porting fixed-function OpenGL code |
| `libnbt-frontend` | A front end: frames scaled to the panel, an audio queue, controls laid out per pad family, an overlay, menus, save files |
| `libnbt-retro` | A libretro host: one statically linked core as an application, with a game list, saves, states and a pause menu |
| `libnbt-ui` | NBT Manager's look for any application: pages, menus, dialogs, waits, its brand themes and seven languages, on LVGL 9 ([docs/ui.md](docs/ui.md)) |
| `libnbt-tls` | `TlsClient`: TLS 1.2 over any transport, on mbedTLS |

The API is described in [docs/api.md](docs/api.md); the bridge contract it
implements is `NBTFoundry/manager: docs/app-bridge.md`. Porting an existing
program: [docs/porting.md](docs/porting.md), with step-by-step skills for AI
agents in [.claude/skills/](.claude/skills/).

## A minimal application

```cpp
#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/app/video.hpp"
#include "nbt/controller/input.hpp"

int main(int argc, char** argv) {
  nbt::app::log_init("hello");                  // lines in the application's log
  nbt::app::Lifecycle lifecycle;
  if (int rc = lifecycle.init(argc, argv)) return rc;
  nbt::app::log_install_crash_handlers();

  nbt::app::VideoEgl video;                     // the head unit's panel, or an X11 window
  if (lifecycle.is_user_mode() && !video.init(lifecycle.surface_id())) return 1;
  if (!lifecycle.send_ready()) return 1;        // the manager shows the application

  nbt::controller::Input controller;
  while (!lifecycle.stopping()) {
    controller.poll(lifecycle.controller_fd(), &on_controller, NULL);
    draw();
    video.swap();
    bool settings_changed = false;              // heartbeat, status line, live settings
    lifecycle.tick(nbt::app::monotonic_ms(), "Running", &settings_changed);
    if (settings_changed) apply(lifecycle.settings());
  }
  video.shutdown();
  lifecycle.close_fds();
  return 0;
}
```

## Build and test

Linux host (gcc, Python 3, X11, EGL and GLESv2 development files; Xvfb for the
window tests). Third-party code is in submodules (`third_party/`):

```sh
git submodule update --init
make -j"$(nproc)" host               # libraries, unit tests, smoke app
make test                            # unit tests, smoke tests, neutrality check
make test-asan                       # the same under AddressSanitizer/UBSan
make check-static-init               # no static constructors in any object
make check-readers NBT_MGR_DIR=../manager   # bridge readers match the manager's
build/ui-gallery --out DIR           # every UI page in each theme and language, as pictures
```

Build the Evo libraries and original NBT probes with the NBT toolchain
([native applications](docs/native-apps.md)).

```sh
make toolchain                       # once: the NBT toolchain release the SDK pins
make qnx qnx-check
make QNX_CPU=x86 module-probe guest-probe   # original NBT, in build/x86/
```

`qnx-check` checks that `kdMain` is exported and, with a QNX 6.5.0 SP1
sysroot at hand (`QNX65_SP1_SYSROOT`), that every import exists on the car.
Only `nbt-runner` (`make nbt-runner`, shipped with NBT Manager) still needs
the SDP: `QNX_ENV` and `QNX_SCREEN_LIBDIR`.

Libraries go to `build/lib/libnbt-{sdk,audio-mixer,gles2}-{host,asan,qnx}.a`.

## Using it from an application

Include `nbt-sdk.mk` from the application's Makefile; it builds the SDK into
the application's build folder and gives the include and link flags:

```make
NBT_SDK_DIR ?= ../sdk
NBT_SDK_BUILD_DIR := $(abspath build)/sdk
include $(NBT_SDK_DIR)/nbt-sdk.mk

CXXFLAGS += $(NBT_SDK_INC)

build/app-host: $(APP_OBJS) $(NBT_SDK_HOST_LIBS)
	$(CXX) $(APP_OBJS) $(NBT_SDK_HOST_LIBS) $(NBT_SDK_HOST_LDLIBS) -o $@

# The head unit: objects compiled with $(NBT_MOD_CXX) $(NBT_MOD_CXXFLAGS),
# linked as a module (nbt_module_link) or, for GPL or LGPL code, a guest.
build/nbt-app.guest: $(APP_MOD_OBJS) $(NBT_SDK_MOD_DEPS)
	$(call nbt_guest_link,$@,$(APP_MOD_OBJS),MPL-2.0)
```

With the UI kit, add `$(NBT_SDK_UI_INC)` and link `$(NBT_SDK_UI_HOST_LIBS)`
(and `_ASAN_`, `_QNX_`; modules and guests have it):
[docs/ui.md](docs/ui.md).

[`tests/smoke_app.cpp`](tests/smoke_app.cpp) is a complete small application;
the applications built on the SDK are listed in [docs/porting.md](docs/porting.md).

## Releases

The SDK is source: each application builds it in its own build folder. A
release is an annotated tag `vX.Y.Z` on `main` with notes on GitHub and no
files: what changed for applications, the bridge version and module ABI it
serves, and the NBT toolchain release it pins (`module/flags.mk`,
`module/toolchain.sha256`). Applications pin the tagged commit in their
`release/sdk.ref` (the full commit, so builds stay exact) and name the version
in their README. A release is made when applications need a change; tags are
never moved or deleted. While the version is 0.x, a minor release may change
the API.

## Rules the code follows

- C++11 and C99, no exceptions, no RTTI, and nothing that runs before `main`
  (`make check-static-init`).
- Bounded buffers; no allocation on the input and settings paths.
- One `Lifecycle` and one open `AudioPcm` per process.
- Nothing specific to one application: `make check-generic` runs with `make test`.
- Third-party code in git submodules under `third_party/` (`libretro.h` from
  libretro-common, the 8x8 font from font8x8, mbedTLS); notices in
  `legal/NOTICE.txt`.
- The bridge readers are copies of the manager's (see [READERS](READERS)).

## License

Copyright (c) 2026 Fabien Poussin. Original code, tests, build scripts and documentation are licensed under **MPL-2.0**; see [LICENSE](LICENSE).

Original NBTFoundry logos, artwork and screenshots are under **MPL-2.0**, including copies in other NBTFoundry repositories. Third-party code, fonts, game data and their notices retain their own terms. Copyright permission for artwork does not grant trademark rights or imply endorsement by BMW AG or id Software.

The SDK is not marked Incompatible With Secondary Licenses. MPL section 3.3 permits the additional GPL licensing required when it is combined with GPL-covered applications.

See [legal/README.md](legal/README.md) for third-party license notices.
