---
name: port-perf
description: Make an application ported to the NBT App SDK run at full speed on the head unit - what to measure on the desktop, in the QNX 6.5 VM and in the car, and what to change when it runs late (frame skip, filter, resolution, a lighter core, the module build). Use when a port is slow, stutters, crackles or the user reports frame rates.
---
<!-- SPDX-License-Identifier: MPL-2.0 -->
# Performance

The head unit's ARMv7 CPU is shared with iDrive: an application on screen
runs at iDrive's priority (services two below), and is stopped while iDrive is
shown. Only the car gives
real numbers; the desktop and the VM find regressions and hot spots.

Where each measure is valid:

| Where | Measures | Not valid for |
| --- | --- | --- |
| Desktop host build | hot spots (`perf record`/`perf report` on `build/nbt-<name>-host`), allocation counts, relative change between two commits | absolute speed |
| QNX 6.5 VM | that it runs; crash and hang behaviour | any timing: no GPU, emulated CPU |
| Car | frame rate and the core's time per frame (the app's **Show FPS** setting; libnbt-retro logs both per game), sound, CPU (`pidin` over SSH, if the user agrees) | |

Frame rates without the driver: the runner logs `N frames presented in all`
at the end of a run, and the log's `--- <time> started/exited` lines give its
length. An emulator on libnbt-retro logs `core: N frames, X ms each on
average, Y ms the slowest` when a game closes: the headroom left at 16.7 ms.
A game at full frame rate that still plays slowly is slow inside the
emulated machine (Metal Slug 2 on its own board): an emulated CPU clock
setting fixes that, not frame skip. A swap waits for the display; a frame that is already late should not
(`VideoEgl::set_swap_interval(0)`, libnbt-retro does it by itself).

In the car (the user runs it, port-car-test writes the steps): one scene, the
same game or level each time, for a minute; note the FPS shown, whether sound
crackles, and whether the controls lag. Ask for the app's log too (car-logs,
in the manager repository), with **Debug log** on.

When it runs late, in this order (cheapest first; ask before changing defaults):

1. **Settings the user can already choose:** `frameskip` `auto` (frames not
   drawn while late; the core must ask with `GET_AUDIO_VIDEO_ENABLE`), filter
   `nearest`, `sound` `off` to see whether audio is the cost.
2. **Our code:** draw once per frame, one texture upload of the frame (no
   per-pixel conversion on the CPU when GL can do it), no allocation or file
   I/O in the frame loop, no `glFinish`/`glReadPixels`. Screens on the UI
   kit (port-ui) already draw only what changed and sleep when nothing
   did: fill the `Page` from state, never rebuild it from a timer; a
   `Custom` changes its `key` only when what it shows changed.
3. **Upstream's own speed options** (core options, compile-time switches,
   a dynarec): expose them as settings (port-package) or set them at build.
4. **A lighter upstream:** another core or an older branch of the same
   project (for example a 2010-era libretro core), with the same application
   around it. That is a new survey (port-survey): ask the user.
5. **The module build** (port-module): modern Clang with LTO may be faster
   than GCC 4.8.3; measure both on the same scene. Guests pay for the GL
   stream: count the GL calls per frame first.

Rules:

- Change one thing at a time and measure it the same way; keep the numbers
  (scene, setting, FPS) in the memory note and in the commit message.
- Never trade correctness for speed silently: a default that drops frames or
  sound is the user's decision.
- NEON works in the car: `-mfpu=neon` for the code that uses it. A NEON load
  or store at an address that is not a multiple of its element size faults
  (`SIGBUS`), in the VM too. Unaligned memory access stays off.
