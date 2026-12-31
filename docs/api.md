<!-- SPDX-License-Identifier: MPL-2.0 -->
# NBT App SDK API

Everything is in namespace `nbt::app` unless noted, under `include/nbt/`. The
SDK is C++11 without exceptions or RTTI, allocates nothing at start-up, and
has no static constructors. On the head unit it targets QNX 6.5 ARMv7.

## Libraries

```mermaid
flowchart LR
  APP["Your application"] --> MIXER["libnbt-audio-mixer<br/>AudioMixer"]
  APP --> SDK["libnbt-sdk<br/>Lifecycle · Settings · Log<br/>VideoEgl · AudioPcm · AudioRoute<br/>InputMixer · BackGesture · child programs<br/>controller &amp; gamepad readers"]
  APP --> GLES2["libnbt-gles2<br/>GL1 → GLES2 shim"]
  APP --> UI["libnbt-ui<br/>pages · dialogs · themes<br/>texts · fonts (LVGL 9)"]
  MIXER --> SDK
  UI --> SDK
```

| Library | Contents | Needs |
| --- | --- | --- |
| `libnbt-sdk` | everything in `src/` | libc, pthread, EGL, GLESv2; X11 on a host, Screen on QNX |
| `libnbt-audio-mixer` | `AudioMixer` | `libnbt-sdk` |
| `libnbt-gles2` | the GL1-to-GLES2 shim | GLESv2 |
| `libnbt-frontend` | frame drawing, audio queue, pad profiles, overlay, save files | `libnbt-sdk`, GLESv2 |
| `libnbt-retro` | the libretro host | `libnbt-frontend`, `libnbt-ui`, a libretro core |
| `libnbt-ui` | the UI kit: pages, dialogs, waits, menus in NBT Manager's look and themes, texts in thirteen languages ([ui.md](ui.md)) | `libnbt-ui-text`, `libnbt-ui-fonts`, `libnbt-lvgl` (LVGL 9, MIT), `libnbt-sdk` |
| `libnbt-ui-text` | texts in thirteen languages without the kit or LVGL (`nbt/ui/text.hpp`, `NBT_SDK_TEXT_*_LIBS`) | libc |
| `libnbt-tls` | `TlsClient`, on mbedTLS 3.6 (Apache-2.0) | libc |
| `nbt-asound.so` | the head unit's libasound PCM playback API over `AudioPcm`, for a program that loads its libasound at run time (Audio, below) | built with the SDK (`$(NBT_SDK_ASOUND)`); the car's libc and libsocket |

Link order: `libnbt-retro`, `libnbt-frontend`, `libnbt-ui`, `libnbt-ui-text`, `libnbt-ui-fonts`,
`libnbt-lvgl`, `libnbt-audio-mixer`, `libnbt-gles2`, `libnbt-sdk`
(`NBT_SDK_FRONT_*_LIBS`, `NBT_SDK_UI_*_LIBS` from `libnbt-ui` on; a core's
objects before them); `libnbt-tls` (`NBT_SDK_TLS_*_LIBS`) anywhere, it needs none of them. On QNX, link
with `-Wl,--dynamic-list,qnx/exports.list` so that `kdMain` is exported:
libKD looks it up when the SDK opens it at run time.

## An application's main loop

```mermaid
sequenceDiagram
  participant M as NBT Manager
  participant A as Application
  M->>A: start (--ready-fd, --lease-fd, NBT_* environment)
  A->>A: Lifecycle::init — lease lock, capabilities, settings
  A->>A: VideoEgl::init on NBT_SURFACE
  A->>M: send_ready() — "R"
  loop every frame
    M-->>A: controller / gamepad datagrams
    A->>A: controller::Input::poll, gamepad::Input::poll
    A->>A: render, VideoEgl::swap
    A->>M: tick() — heartbeat "R", status line (1 Hz)
    A->>A: tick() reloads NBT_SETTINGS_FILE
  end
  M->>A: SIGUSR1 (show) / SIGTERM (stop)
  A->>A: stopping() → shut down, close_fds()
```

```cpp
#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/app/video.hpp"
#include "nbt/controller/input.hpp"

int main(int argc, char** argv) {
  nbt::app::log_init("hello");
  nbt::app::Lifecycle lifecycle;
  if (int rc = lifecycle.init(argc, argv)) return rc;
  nbt::app::log_install_crash_handlers();

  nbt::app::VideoEgl video;
  if (lifecycle.is_user_mode() && !video.init(lifecycle.surface_id())) return 1;
  if (!lifecycle.send_ready()) return 1;

  nbt::controller::Input controller;
  while (!lifecycle.stopping()) {
    const uint64_t now = nbt::app::monotonic_ms();
    controller.poll(lifecycle.controller_fd(), &on_controller, NULL);
    draw();
    video.swap();
    bool settings_changed = false;
    lifecycle.tick(now, "Running", &settings_changed);
    if (settings_changed) apply(lifecycle.settings());
  }
  video.shutdown();
  lifecycle.close_fds();
  return 0;
}
```

## Lifecycle — `nbt/app/lifecycle.hpp`

The application's side of the bridge described in
`NBTFoundry/manager: docs/app-bridge.md`. One instance per process.

| Call | Purpose |
| --- | --- |
| `int init(argc, argv)` | Parses `--ready-fd`/`--lease-fd` (both or neither), takes a shared lock on the lease, reads `NBT_LAUNCH`, `NBT_SURFACE`, `NBT_BRIDGE_CAPS` and the descriptors of granted capabilities, loads settings, installs signal handlers. Returns 0 (run), 1 (lease or surface unusable), 2 (usage error). |
| `static bool is_bridge_arg(arg)` | Whether `arg` is `--ready-fd` or `--lease-fd` (each takes a value), to strip them from argv. |
| `is_check_mode()`, `is_user_mode()`, `can_show()` | `NBT_LAUNCH=check` is a health check without display or input. |
| `is_service()` | Capability `service` (bridge 1.9): this process is the application's background service (below). |
| `has_cap(name)`, `bridge_caps()` | The granted capabilities. |
| `surface_id()`, `status_fd()`, `controller_fd()`, `gamepad_fd()` | Descriptors of granted capabilities, or -1. Input descriptors are validated datagram sockets, made non-blocking. |
| `data_dir()` | `NBT_DATA_DIR`, the application's private folder. |
| `assets_dir()` | `NBT_ASSETS_DIR`, the files the package carries besides the executable (`package.py --assets`, NBT Manager 0.20.1 and later), read only; `""` without them. Modules and guests read them there too. |
| `language()` | Manager's effective screen language at launch (`en`, `fr`, `de`, `it`, `es`, `zh`, `ja`, Manager 0.21.0+; `cs`, `pl`, `pt`, `ru`, `ko`, `zh-TW`, Manager 0.56.0+). Automatic follows iDrive, a manual choice overrides it. Defaults to `en` on older managers or invalid values. Restart the app after changing Manager's language. |
| `settings()`, `settings_generation()` | `NBT_SETTING_*` values overlaid with `NBT_SETTINGS_FILE` (capability `live-settings`). |
| `send_ready()` | Writes the readiness byte. |
| `tick(now_ms, status, &changed)` | At most once a second: heartbeat, settings reload, status line. A failed heartbeat (the manager went away) stops the application. |
| `Lifecycle::Beat beat(lifecycle);` | Around one call that blocks the main loop for seconds (a core loading a big game, a library's start-up): the heartbeat is kept up until it goes out of scope, for at most 30 s, so the manager does not stop the application as silent after 3 s. A native application beats from a thread; a module or guest asks the runner (host ABI `app_busy`, NBT Manager 0.33 or later: an older runner does not, and the call is unprotected as before). Does nothing before `send_ready()`. The retro frontend wraps game loads and unloads in it. |
| `stopping()`, `request_stop()`, `consume_show_requested()`, `show_requested()` | SIGTERM/SIGINT stop; `request_stop()` also writes one fresh heartbeat when already ready so closing gets the full deadline; SIGUSR1 asks to come to the front (`show_requested()` tells without consuming it); SIGPIPE is ignored. |
| `close_fds()` | Closes every bridge descriptor. |

## Settings — `nbt/app/settings.hpp`

`Settings` holds up to 16 key/value pairs (keys: 1–16 of `[a-z0-9_]`,
starting with a letter; values: 1–12 of `[a-z0-9_-]`). It does not know the
application's choices: the application maps the values onto its own settings
and ignores values it does not accept.

- `settings_load_env(&s)` adds `NBT_SETTING_<KEY>=<value>` (key lower-cased).
- `settings_read_file(path, &s, &reason)` reads the manager's snapshot,
  `NBTVALUES1\n` then `key=value\n` lines, with the manager's own checks: a
  regular file (no symlink), owned by the user, mode without group or other
  bits, one link, shorter than 372 bytes. One bad line rejects the file.
- `Settings::parse_values(text, size)` applies that format from memory.

## Log — `nbt/app/log.hpp`

Lines go to stderr, which the manager keeps as the application's log:
`[tag] message`, and `[tag][dbg] message` while debug is on. `log_stage()`
names the current stage, which a crash line repeats:

```
[hello] FATAL sig=11 code=1 addr=0x0 pc=0x... lr=0x... sp=0x... stage=render
[hello] pc in /lib/libc.so.3+0x3e8dc (memcpy+0x1c)
```

On the NBT (x86, no link register), `lr` is the innermost return
address found on the stack; `lr=0x0` and no `lr in` line when none is found.

Logs are included in car crash reports. Never log VINs, Wi-Fi SSIDs or BSSIDs,
MAC or IP addresses, Bluetooth device names, ROM or game file names, or user
file paths.

## Input

| Header | API |
| --- | --- |
| `nbt/controller/input.hpp` (`nbt::controller`) | `Input::poll(fd, deliver, ctx)` and `Input::feed()` decode capability `controller`: the iDrive knob (detents), push, tilts, MENU, BACK, OPTION, COM, MEDIA, NAV, MAP and the favourite keys 1–8 (an application with no use for these declares `number-keys` in `bridge-optional`, and iDrive runs its favourites with them). Keys count only after every key was seen up; a lost link releases them. |
| `nbt/gamepad/input.hpp` (`nbt::gamepad`) | `Input::poll(fd, now, deliver, ctx)` decodes capability `gamepad` (sequence, staleness, neutral arming) for one pad (`Input(pad)`, the first by default); `Pads::poll` reads every pad on the descriptor (`state(pad)`; `merged()`, all of them as one for menus); `Navigation` turns the D-pad into menu presses with repeat. `nbt_gamepad_axis()` applies a dead zone. |
| `nbt/app/input_mixer.hpp` | `InputMixer`: up to 4 sources × 512 keys; a key is down while any source holds it. `SourceSink` feeds one source. Types from `InputAction::kAppAction` pass through. |
| `nbt/app/back_gesture.hpp` | `BackGesture`: tap (release before 400 ms), double tap (second tap within 350 ms), hold (600 ms), long hold (1400 ms, before the manager's own 2000 ms BACK escape). `update()` takes the key level; `poll()` reports holds. Timings are configurable. |

```mermaid
stateDiagram-v2
  [*] --> Up
  Up --> Down: press
  Down --> Up: release < tap_max → Tap / DoubleTap
  Down --> Held: poll ≥ hold_ms → Hold
  Held --> LongHeld: poll ≥ long_hold_ms → LongHold
  Held --> Up: release (no tap)
  LongHeld --> Up: release (no tap)
```

## Video — `nbt/app/video.hpp`

`VideoEgl::init(surface_id, &config)` opens a window and posts a black frame
so the manager can bind the surface. On GL targets it makes the context current.

- Head unit: a full-panel window bound to `NBT_SURFACE`, through libKD if it
  loads, else QNX Screen.
- NBT (x86): applications supply CPU frames. `cpu_only()` is true and frames go through
  `present_pixels(pixels, width, height, pitch, layout)` (XRGB8888 or RGB565),
  scaled by a whole factor and centred on black. The NVIDIA KD/EGL window
  uses the WAL id that reads `NBT_SURFACE`'s decimal digits as hex. The SDK
  prefers a CPU lock. If locking is unavailable before window creation,
  it can upload the same pixels through a private GLES 2 context using the
  unit's ContentShader binaries. This path requires a successful first swap.
  The guest still has no GL context. A display call that exceeds its deadline
  ends the program. `swap()` does nothing there.
  Programs link no EGL, GLES 2 or QNX Screen there (`libnbt-gl-none`
  answers gl* calls with nothing; a module's or guest's GL calls stop it), and
  `NBT_VIDEO_GL` is 0. What the SDK draws with GL takes its CPU path by
  itself: the UI kit's pages and surfaces, `ui::Window::present_over()` for
  a picture with a page over it, the front end's `FrameVideo` and
  `Overlay`, the libretro host.
- Desktop test of that path: `NBT_VIDEO_CPU=1` (or `=WxH`) opens a window
  without GL, shown by `present_pixels()` alone; `NBT_VIDEO_CPU_LOG=1` logs
  each frame's size and sum (`video: cpu frame N WxH sum X`), the sum
  nbt-runner's fake video logs in the QNX 6.5 VM (`tests/test_cpu.py`,
  `make vm-cpu QNX_CPU=x86`).
- Linux host: an X11 window (`config.host_title`, default size 1280×480).
  `poll_event()` reports key presses as `HostKey` values (printable ASCII
  lower-cased, or a named key), window resizes and the close button.
- `swap()` waits for the display. `set_swap_interval(0)` makes it return at
  once, for a frame that is already late (waiting costs it a whole refresh
  more); `set_swap_interval(1)` waits again. An older NBT Manager's runner
  always waits. libnbt-retro does this by itself.

## Video decoding — `nbt/app/video_decoder.hpp`

`VideoDecoder::open(stream, placement)` builds the head unit's hardware H.264
pipeline onto a LayerManager surface (`placement.surface`, a size of 0: the
panel); `decode(au, size)` hands it one access unit (Annex B), shown as soon
as it is decoded. Until an IDR picture, and after one it could not take in
time, it drops pictures (`kSkipped`, `kBusy`) and `wants_keyframe()` says to
ask the source for one; `kFailed`: open again. Native programs only;
[video.md](video.md).

## Audio

| Header | API |
| --- | --- |
| `nbt/app/audio_pcm.hpp` | `AudioPcm::open(rate, render, ctx, route_wanted)`: stereo S16LE output through libasound loaded at run time (io-audio on the head unit, ALSA on a host) and a playback thread that calls `render`. `NBT_AUDIO_A2I=<io-amp input>` (from NBT Manager's Native audio setting) plays straight into that input of the head unit through its `liba2i_client` at 44100 Hz instead. `NBT_NO_AUDIO=1` skips the device. One instance per process. |
| `nbt/app/audio_mix.hpp` | NBT Manager's audio mixer: `AudioPcm` plays through it by itself when the host names it in `NBT_AUDIO_MIXER` (every application and service at once, 44100 Hz; its `sample_rate()` says so): the render is called as the mixer asks, `kMixFragFrames` (256, 5.8 ms) at most, else the output is opened. The mixer keeps two fragments per client and more for one that left it empty; its output queues the least of four levels (`mix_level`) and moves to the next when it has played gaps (`AudioPcm::stalls`), kept in `mix_state_path()` until the head unit starts again. Audio threads run at `audio_thread_priority()`: 15 for 4 ms of each 20 ms on the head unit (sporadic), their own priority beyond. `mix_serve` is the mixer, run as `nbt-runner --mixer <address>`. |
| `nbt/app/audio_mix.hpp` (prompts) | `MixPrompts`: voice prompts through the mixer (`NBTMIXP`), no capability. `open()` (the host's `NBT_AUDIO_MIXER`), then per prompt `begin(rate, channels)` (8000-48000 Hz, 1 or 2), `write(pcm, bytes)` (S16LE), `end()`; `played(where)` counts the prompts over by where they played: `kMixPromptPrompter` (the head unit's navigation prompter, as iDrive's own navigation speaks), `kMixPromptMix` (in the mix) or `kMixPromptDropped`. Everything else in the mix is lowered by 12 dB meanwhile. `take_focus()` gives each change of the navigation focus in order (`kMixFocusAsking`, `kMixFocusHeld`: the car's volume control sets the navigation volume, `kMixFocusReturning`, `kMixFocusNone`), -1 when none waits (an older mixer sends none): the car's volume steps while it is taken or given back are not the driver's. False from `open()` with an older mixer: play the prompt yourself. |
| `nbt/app/audio_a2i.hpp` | `A2iOutput`: blocking 16-bit stereo playback into one io-amp input through the head unit's `liba2i_client` (`NBT_A2I_LIB` for a test double); what `AudioPcm` uses under `NBT_AUDIO_A2I`. |
| `nbt/app/audio_route.hpp` | `AudioRoute`: builds and releases the head unit's audio connection with `audioconn` (default connection 0xb8). `NBT_AUDIO_CONN` overrides the connection (0 turns routing off), `NBT_AUDIOCONN` the binary, and `<data_dir>/audio-conn` names another connection. With `NBT_AUDIO_ROUTE_NOTE=<file>` (set by the manager), the connection is noted there (`NBTROUTE1 <pid> <connection, hex>`) from before it is built until it is released. With `NBT_AUDIO_TABLE=<file>` (ConnectionMaster's table as NBT Manager publishes it, `NBTTABLE1[ <connection, hex>]...`), the route learns which connection its own took the place of (the driver's music) and builds that one again when it releases its own for good, unless another source took its place since. `refresh()` releases and builds it again: `AudioPcm` calls it when its output plays again after it stood still (the head unit back from standby, where the car dropped the connection and the output took nothing; it tries until then) |
| `nbt-asound.so` (`asound/`) | For a program written against the head unit's libasound (`<sys/asoundlib.h>`, QNX's PCM API) that loads it at run time: pointed at this library instead, what it plays goes through `AudioPcm`, so through NBT Manager's mixer, or the output and audio connection the Native audio setting gives. Playback only, one channel per process, block mode, 16-bit, 1 or 2 voices, 8000-48000 Hz (another rate than the output's, which the info call reports, is converted linearly). A write waits for room in `frags_max` fragments; playback starts once they are full (`SND_PCM_START_FULL`) or hold one; a queue that ran dry plays silence and starts again the same way, the status staying `RUNNING`. The audio connection is wanted from the first sound until 10 s after the last. `snd_pcm_plugin_flush` plays the queue out. Exports `snd_*` only. Tests: `make test-asound` (host, into the mixer), `make vm-asound` (QNX 6.5 SP1's loader). |
| `nbt/app/audio_mixer.hpp` | `AudioMixer` (libnbt-audio-mixer): 16 channels of 8-bit unsigned or 16-bit signed mono samples, each with a 16.16 step and left/right volume, mixed over an optional music renderer. Muting also releases the audio connection. |

## GL1 → GLES2 shim — `nbt/gles2/gles2_compat.h`

C99. Fixed-function calls (`glBegin`/`glEnd`, the matrix stack, `glColor`,
`glTexCoord`, client arrays, fog, `glAlphaFunc`, `glTexEnv`) mapped onto
GLES2 shaders and a vertex batch, for porting desktop OpenGL 1.x renderers.
Texture-coordinate generation and display lists are accepted and do nothing.
Include it instead of
`GL/gl.h`; call `gles2_batch_init()` once the context is current and
`gles2_batch_shutdown()` before it goes. `gles2_set_viewport_mapping()` and
`gles2_set_gamma()` control scaling and gamma. Errors are logged as
`[nbt-gles2] ...`.

## Files — `nbt/app/files.hpp`

An application granted `files` (bridge 1.5) reads the files the user sent
from the phone or imported from a USB stick in `Lifecycle::files_dir()`
(`NBT_FILES_DIR`); the folder is NBT Manager's, the application only reads
it. `FileList::load(dir, extensions)` lists it: regular files with names the
manager stores, the given extensions in any case, sorted without regard to
case, at most 512. `read(i, max, &size)` reads one into memory without
following a link. Saves and the like belong in `data_dir()`.

When one game is several files (a CD image's cue and bins), the package
declares `--bridge-files <exts>|<MiB>|<MiB>|folders=<exts>`, the extensions
of the file that makes a folder one game (`m3u,cue`): NBT Manager then imports
a folder, or a zip archive, from a USB stick holding one whole, as a game
folder (one level). `load(dir, extensions, folder_mains)` lists each game folder as one
entry: its name, the size of its files, and in `file` the file to open, the
one whose extension comes first in `folder_mains` (`{"m3u", "cue", ...}`);
`path(i)` gives that file's path. The retro front end takes the list as
`HostConfig::folder_mains`. Without `folder_mains`, folders are left out.

## Full-screen applications — bridge 1.6

For an application that places its own surface on the panel (Android Auto),
declared optional in its package (`tools/package.py --bridge 1.6
--bridge-optional hold,car-data,net`):

- **Focus hold** (`hold`): `Lifecycle::request_hold(kHold)` while on screen,
  `kPeek` while iDrive's own favourites bar is shown over it, `kRelease` when
  it leaves. `hold_state()` reads the answer: 1 held, 2 aside (iDrive took the
  screen: leave it; a new `kHold` comes back). Poll it from the main loop.
- **Car data** (`car-data`, signed `--bridge-cds name,name`):
  `nbt::app::CarData` (`nbt/app/car_data.hpp`), `init()` then
  `read(name, value, size, &sequence)`: iDrive's own text, usually JSON
  (`{"gear":2}`); nothing until the car gives a value. In every form (a
  module or guest needs the runner of an NBT Manager after 0.5.3).
- **Network** (`net`, signed `--bridge-net tcp:<port>@uap0+wfd0`): NBT Manager
  lets those connections in while the application runs;
  `Lifecycle::net_rules()` is the rules when they are open, else empty.
- **Two pads** (`gamepad`, `--bridge 1.23`): a second USB pad's states on
  the same descriptor, byte 1 numbering the pad (`nbt_gamepad_wire_state.pad`,
  0 or 1; read with `gamepad::Pads`). Each pad keeps its number while
  plugged in and has its own family (an Xbox pad and a DualShock 4 together).
  An older declaration gets the first pad only.
- **Controller** (`controller`, `--bridge 1.15`): the decoded iDrive
  controller on `Lifecycle::controller_fd()` while iDrive is held for it (the
  answer 1), read with `nbt::controller::Input` as on a surface; a released,
  disconnected state when it is aside. An older declaration gets nothing.

The wire formats are the manager's (`nbt/bridge_hold.h`, READERS); the
manager's `docs/app-bridge.md`, components 5-7, describes the rest.

## Touch pointer input

A package using the manager's surface can declare `--bridge 1.10 --bridge-uses show
--bridge-optional touch`; one that places its own surface and holds iDrive,
`--bridge 1.14 --bridge-optional hold,touch` (frames arrive while iDrive is
held for it). In native programs, modules and guests,
`Lifecycle::touch_fd()` supplies the input descriptor, or -1 when unavailable.
Create one `nbt::touch::Pointer` per input stream and poll it each frame.

```cpp
#include "nbt/touch/input.hpp"

void pointer_event(void* context, const nbt::touch::Event& event);
// In the application's main loop, with pointer kept across frames:
pointer.poll(lifecycle.touch_fd(), width, height, &pointer_event, context);
```

The callback receives Down, Move, Up and Cancel in order, with x/y scaled to
the supplied drawable size. Commit a tap on Up and discard it on Cancel.
The first finger down drives the pointer. Multitouch apps can read one datagram
into `kMaxBytes + 1` bytes and use `nbt::touch::decode` for the full frame.
Keep controller navigation available on units without a touch screen.

## Microphone — `nbt/mic/input.hpp`, bridge 1.16

A package with a screen (`show` or `hold`) declares `--bridge 1.16
--bridge-optional mic`; shown to the driver as "microphone". In a native
program, `Lifecycle::mic_fd()` is the descriptor, or -1 (modules and guests:
not yet). `nbt::mic::Input::request(fd, true)` asks for the microphone,
`false` lets it go; `poll(fd, delivery, ctx)` hands over mono S16LE samples at
`rate()` (16000 Hz). NBT Manager records only while the application asked and
is on screen: `on()` false with `reason()` `NBT_MIC_OFF_NOT_SHOWN` while it is
not, `NBT_MIC_OFF_UNAVAILABLE` when the car's input did not open (tried again
every 5 s). `lost()` counts datagrams missed. The wire is the manager's
(`nbt/mic_wire.h`, READERS).

## Panel — `Lifecycle::panel_surfaces`, bridge 1.17

For a program that holds iDrive (`hold`) and draws its own Screen windows:
declare `--bridge 1.17 --bridge-optional hold,panel`. `panel_surfaces(&picture,
&overlay, &bar)` gives the LayerManager surfaces to name the windows after
(`SCREEN_PROPERTY_ID_STRING` = the number, all three panel-sized); NBT Manager
then composes them as `request_hold()` says: kHold the overlay over the
picture, kPeek the bar over both with iDrive behind, kRelease iDrive alone.
False without the grant (an older manager, another application has them):
place the windows yourself. Never call LayerManagerControl with it.

## Diagnostics — `nbt/app/diag.hpp`, bridge 1.8

UDS requests to the car's control units, sent by NBT Manager as the car's one
tester (declared `--bridge 1.8 --bridge-optional diag --bridge-diag
12:read+codes+clear`; the manager's `docs/diag-bridge.md`):

- A native program only: in a module or guest `init()` fails.
- `nbt::app::Diag`, `init()`, then `read(ecu, did, ...)` (22),
  `codes(ecu, mask, ...)` (19 02), `clear(ecu)` (14, only parked), or
  `request(ecu, uds, ...)` for any request the policy allows: with bridge
  1.9, `control` writes (2E), input/output control (2F) and routines (31),
  only parked unless the rule adds `drive`; with bridge 1.24,
  `mhd-monitor` sends exactly `2C 88 01` (MHD's monitor block: `6C 88` and
  its data, `7F 2C` without MHD), e.g. `12:read+mhd-monitor`; with bridge
  1.27, `mhd-control` sends exactly MHD+'s live controls: `2F 01 00`-`03`
  (map slot) and `2F 03 00`/`01` (Max Cooling) only parked, whatever `drive`
  says, and `2F 02 00`-`02` (exhaust flap: OEM, open, closed) at any speed;
  the answer is `6F` and the two bytes, `7F 2F` without MHD+. The driver
  sees each class as a permission before the app installs (the manager's
  `docs/permissions.md`).
- Each call blocks until the answer: call it off the drawing thread. Calling
  `cancel()` from another thread aborts an in-flight request and makes
  further calls return `kCancelled` immediately. A negative answer is `kOk`
  with its code in `nrc`; `kRefused`, `kNoRoute`, `kNotParked`, `kBusy` say
  why nothing was asked.
- `last_via()`: the gateway or the head unit's MOST tunnel, for the last
  answer; `kNoRoute` with `kViaMost` is a unit the tunnel does not reach.
- Native programs only: in modules and guests `init()` is false (`kNoChannel`).

## SOME/IP — `nbt/app/someip.hpp`, bridge 1.18

SOME/IP to the car's control units (the Supra's KOMBI), opened by NBT
Manager, which lets out only the requests the signed policy names (declared
`--bridge 1.18 --bridge-optional someip --bridge-someip
kombi:b006:0002-0004`; the manager's `docs/someip-bridge.md`):

- `nbt::app::Someip`, `init()` (from `NBT_SOMEIP_FD`), then
  `connect("kombi", timeout_ms)`: a stream socket that behaves like the TCP
  connection to the unit. Write whole SOME/IP messages, read what the unit
  sends; end of file when the unit closes it or the manager refused a
  message. `close()` it when done; 7 at most at once.
- `connect()` fails with `EACCES` (unit not in the policy), the connection's
  own error (`ECONNREFUSED`, `ETIMEDOUT`), `EMFILE` or `ENOTCONN`.
- `send_now(unit, messages, sizes, count)`: async-signal-safe, for a fatal
  signal handler; the manager delivers them on a fresh connection even after
  the process ended.
- `nbt/someip_wire.h`: the channel's codec (`src/readers/someip_wire.cpp`,
  the manager's own, READERS).
- Native programs only: modules and guests have no SOME/IP yet.

## DSI — `nbt/app/dsi.hpp`, bridge 1.19

Clients of iDrive's own services (Bluetooth GAP, the speech scenario...),
held by NBT Manager, which lets out only the requests and notifications the
signed policy names (declared `--bridge 1.19 --bridge-optional dsi
--bridge-dsi BSS_GAP.SGBluetoothGap:35.0:13+18:80000001`; the manager's
`docs/dsi-bridge.md`):

- `nbt::app::Dsi`, `init()` (from `NBT_DSI_FD`), then
  `open("<role>.<interface>", handlers, timeout_ms)`: a client number (0-7).
  Its handlers run on Dsi's thread: `attached` (requests go out now; again
  after each `detached`), `message` (type, id, sequence and the bytes the
  service sent), `refused` (a request or notification that went nowhere).
- `open()` fails with `EACCES` (not in the policy), `ENODEV` (no such
  service), `EBUSY`, `EMFILE`, `ETIMEDOUT`, `EINVAL` or `ENOTCONN`.
- `request(client, id, bytes, size)`, `notify(client, id)` from any thread;
  `close(client)`.
- `nbt/dsi_wire.h`: the channel's codec (`src/readers/dsi_wire.cpp`, the
  manager's own, READERS).
- Native programs only: modules and guests have no DSI.

## Phones on USB — `nbt/app/accessory.hpp`, bridge 1.19

Android phones on the head unit's USB in Android Open Accessory mode,
through NBT Manager (declared `--bridge 1.19 --bridge-optional accessory`;
the manager's `docs/accessory-bridge.md`). The manager switches phones with
the application's identity and keeps iDrive's accessory driver away. One
process holds USB at a time: declared optional, the application starts without
the channel while another holds it (`init()` fails: carry on without USB);
declared with `--bridge-uses`, its start is refused.

- `nbt::app::Accessory`, `init()` (from `NBT_ACCESSORY_FD`), then
  `hello(identity, timeout_ms)`: a session. Another `hello()` (or a new
  process on the same descriptor) starts over: earlier links close, the
  accessories are told again.
- `devices(out, max)`: the accessories ready to open (key, vendor, product,
  when told); `take_present_at_start(key)`: true once for one already in
  accessory mode before the session (a session of another process may run
  on it: `reset(key)` it). `switch_phones(min_age_ms, timeout_ms)`: how many
  devices it switched.
- `open(key, timeout_ms)`: a link (0-3). `receive(link, callback, user)`:
  each read in order on Accessory's thread, `NULL` when receiving ended
  (`why(link)`); queue and return. `write(link, bytes, size, timeout_ms)`
  waits for the transfer; `abort(link)`, `close(link, timeout_ms)`.
- Failures set `errno`: `ENOTCONN`, `ETIMEDOUT`, `ENODEV`, `ENOENT` (not
  plugged in), `EBUSY`, `EIO`, `EBADF`, `ECANCELED`, `EINVAL`.
- `nbt/accessory_wire.h`: the channel's codec (`src/readers/accessory_wire.cpp`,
  the manager's own, READERS).
- Native programs only: modules and guests have no USB.

## The car's Wi-Fi — `nbt/app/wifi.hpp`, bridge 1.21

What a phone needs to join the car's Wi-Fi, read by NBT Manager (declared
`--bridge 1.21 --bridge-optional wifi`; the manager's `docs/wifi-bridge.md`):

- `nbt::app::Wifi`, `init()` (from `NBT_WIFI_FD`), then
  `ask(NBT_WIFI_HOTSPOT or NBT_WIFI_DIRECT, &ap, timeout_ms)`: `nbt_wifi_ap`
  with up or down, SSID, 0-2 passphrases (the second an older one the car
  may still run), BSSID, IPv4 address and interface. An empty SSID or no
  passphrase: the car keeps none the manager can read.
- Fails with `ENOTCONN`, `EINVAL` or `ETIMEDOUT`. Clear `ap` after use.
- `nbt/wifi_wire.h`: the channel's codec (`src/readers/wifi_wire.cpp`, the
  manager's own, READERS).

## Bluetooth serial links — `nbt/app/spp.hpp`, bridge 1.21

The head unit's SPP links (`/dev/btspp0-7`), opened by NBT Manager, which
hands over the open link (declared `--bridge 1.21 --bridge-optional spp`;
the manager's `docs/spp-bridge.md`):

- `nbt::app::Spp`, `init()` (from `NBT_SPP_FD`), then `list(timeout_ms)`:
  bit n set for each link there now; `open(node, timeout_ms)`: the link's
  descriptor, the caller's to read, write and close.
- `open()` fails with `ENOENT` (no such link now), `EIO` (it did not open),
  `EINVAL`, `ENOTCONN` or `ETIMEDOUT`.
- `nbt/spp_wire.h`: the channel's codec (`src/readers/spp_wire.cpp`, READERS).

## iDrive's favourites bar — `nbt/app/capture.hpp`, bridge 1.22

For the application that holds the panel (`panel`): copies of iDrive's
favourites bar and the panel's bar surface shown or hidden, by NBT Manager,
never LayerManagerControl (declared `--bridge 1.22 --bridge-optional
hold,panel,capture`; the manager's `docs/capture-bridge.md`):

- `nbt::app::Capture`, `init()` (from `NBT_CAPTURE_FD`), then
  `copy(timeout_ms)`: a read-only descriptor of a panel-sized BMP with only
  the bar's band (`nbt_capture_band_rows()`, the top 64 of every 540 rows),
  the caller's to read and close; `bar(visible, timeout_ms)`: the bar surface
  (NBT_PANEL's third) shown or hidden.
- Both fail with `EAGAIN` (no panel, no copy or no window on the bar now),
  `ENOTCONN` or `ETIMEDOUT`; `bar()` with `EIO` when LayerManager refused.
- `nbt/capture_wire.h`: the channel's codec (`src/readers/capture_wire.cpp`,
  READERS).

## Copies of the car's network traffic — `nbt/app/tap.hpp`, bridge 1.21

Copies of the UDP datagrams and TCP segments the signed policy names, as
they pass the head unit; nothing is sent (declared `--bridge 1.21
--bridge-optional tap --bridge-tap udp:30567@vlan73,tcp:30502@vlan73`; the
manager's `docs/tap-bridge.md`):

- `nbt::app::Tap`, `init(handlers)` (from `NBT_TAP_FD`): on Tap's thread,
  `state(rule, on)` once per rule (off: the interface is missing or cannot
  be watched), then `datagram(rule, source, port, body, size)` for a `udp`
  rule's copies and `frame(rule, data, size)` (the Ethernet frame) for a
  `tcp` rule's.
- Copies the application is too slow to take are dropped by the manager.
- `nbt/tap_wire.h`: the channel's codec (`src/readers/tap_wire.cpp`, READERS).

## Car profile — `nbt/app/car_profile.hpp`

`read_car_profile()` reads the car's CarPlay configuration, which the head
unit writes from the vehicle coding on cars with CarPlay coded: its coding
line, manufacturer, model, logo file and the coded CarPlay picture size. False
on a car without one (CarPlay never coded). The make is best taken from the
logo (`OEM_MINI.png`: a MINI keeps BMW as its manufacturer). No capability:
nothing is asked of the manager.

## TLS client — `nbt/app/tls.hpp`, `libnbt-tls`

A TLS 1.2 client over memory, for a protocol that carries TLS records over
its own transport (no car library; the same code on the desktop and the car):

- `nbt::app::TlsClient`, `start(cert_pem, key_pem)` (the client certificate
  and its key, PEM; both `NULL` for none): the ClientHello waits in `take()`.
- `feed(records, size)`: records from the peer, split anyhow. Before
  `connected()` it drives the handshake (answers in `take()`), after it
  decrypts (plaintext in `read()`). False: the session failed, `error()` says
  why.
- `write(plain, size)`: encrypts; the records wait in `take()`.
- `cipher()`: the suite the peer chose. The peer's certificate is not
  checked.
- Suites: ECDHE-RSA, ECDHE-ECDSA and RSA key exchange; AES-GCM, AES-CBC,
  ChaCha20-Poly1305 (`src/tls/nbt_mbedtls_config.h`). Entropy from
  `/dev/urandom`.
- Link `$(NBT_SDK_TLS_QNX_LIBS)` (host: `_HOST_`, sanitizer: `_ASAN_`); its
  notice is in `legal/NOTICE.txt` (`tools/third_party_notices.py` prints it).
  Native programs only.

## Background service — bridge 1.9

An application with a screen never runs in the background; its service does
(`--bridge 1.9 --bridge-uses show --bridge-optional service`; NBT Manager's
`docs/service-bridge.md`):

- NBT Manager starts the same executable a second time, alongside the
  application: `Lifecycle::is_service()` is then true, with no window, no
  controller, gamepad or status line, and every other granted capability.
  It keeps running when the application leaves the screen or ends, and is
  started again after it ends on its own (three times).
- Both have the same `data_dir()`: a local socket there joins them. The
  service's log lines say `<tag>:service` and reach the phone with the
  application's.
- Both may play: NBT Manager's mixer plays every process at once.

## Phone companion — `nbt/app/companion.hpp`, bridge 1.9

A page of a few widgets in the phone app, and the driver's taps back
(`--bridge-optional companion`; NBT Manager's `docs/companion-bridge.md`).
The driver sees "phone screen" before install.

| Form | Declare | NBT Manager |
| --- | --- | --- |
| Native program | `--bridge 1.9` | 0.4.0 |
| Module or guest (the runner passes the page on) | `--bridge 1.11` | 0.8.0 |

- `nbt::app::Companion`, `init()` (false when not granted, or under an older
  runner); then, from the main loop, `begin()`, widgets (`title`, `text`,
  `button`, `toggle`, `choice`, `progress`, `list`, `search`) and `publish()`,
  written only when the page changed. At most 32 widgets, 4 KiB.
- `search(label, query)`: a button that opens a web search for `query` in
  the phone's browser; no event comes back. An older phone app leaves it out.
- `list(id, label, total, first, rows, count)` (bridge 1.11): a long list the
  phone pages through, rows `first` on, as many as fit (at most 50). A tap
  sends the row's key; `Companion::window(event, &first)` tells a request for
  other rows: publish them from `first`. An older phone app leaves the list out.
- `next(&event)` gives the phone's events oldest first: the widget's id and
  its value (empty for a button, `0`/`1` for a toggle, the choice, a row's key).
- The service has the page when the application declares one; the phone shows
  it while that process runs.

## MOST — `nbt/most_wire.h`, bridge 1.2

With capability `most` (and a signed `bridge-most` policy), NBT Manager runs
one MOST client for the application and relays its messages over the
datagram socket `NBT_MOST_FD`: one record per datagram (STATE, REGISTRY,
MESSAGE, RESULT from the host; SEND to it). `nbt/most_wire.h` decodes and
encodes them (`src/readers/most_wire.cpp`, the manager's own codec, READERS).
The contract is NBT Manager's `docs/most-bridge.md`.

## Other programs — `nbt/app/child.hpp`, `nbt/app/payload.h`

An application may start the head unit's tools, or a companion program it
carries: a second executable appended to its own (`$(NBT_SDK_APPEND) app
companion out`, `tools/nbt_payload.py`), so the manager still installs one
signed file.

- `extract_own_payload(dir, name, out, size, &why)` copies the appended
  program to `<dir>/<name>` (mode 0700), normally into `data_dir()`.
- `spawn_child(path, argv, envp, fds, count, own_group, &pid)` starts a
  program with a descriptor map (the child's descriptor i is `fds[i]`, -1
  closed, nothing else inherited; 16 at most), default signal actions and an empty mask:
  QNX `spawn()`, since QNX 6.5's `fork()` fails in a process with threads.
  With `own_group` it leads its own process group.
- `child_environment(environ, first, out, max, keep_preload)` gives a child
  `first` and then this process's environment without the variables `first`
  sets and, unless `keep_preload`, without `LD_PRELOAD`: iDrive preloads its
  graphics stack, which a tool must not load but a program with its own
  window needs.
- `child_exited(pid, &status)` and `stop_child(pid, group, wait_ms,
  term_ms)`: a grace period, then SIGTERM, then SIGKILL.

Modules and guests cannot start programs: there these report `ENOSYS`.

## Front end — `libnbt-frontend`, `nbt/frontend/`

For applications that draw a software frame (an emulator) or want the same
controls over their own renderer. Independent of libretro. Menus, notices
and the frame rate come from the UI kit ([ui.md](ui.md)) over the
application's picture (`WindowConfig::over_picture`). On the NBT
(`cpu_only()`) the frame stays with the CPU: `FrameVideo::init()` (there; on
the desktop `init_cpu()`) keeps a copy of each upload, `cpu_frame()` gives
it, and `ui::Window::present_over()` shows it, placed by `FrameVideo::place()`,
with the page over it.

| Header | API |
| --- | --- |
| `frame_video.hpp` | `FrameVideo`: uploads an RGB565, XRGB8888 or 0RGB1555 frame and draws it at its display aspect, an integer scale or stretched, turned by quarter turns (`FrameOptions::rotation`, libretro's `SET_ROTATION`); filters sharp (crisp pixels with smoothed edges), smooth or nearest. `place()` computes the rectangle. |
| `audio_queue.hpp` | `AudioQueue`: frames from the loop to `AudioPcm`'s thread, resampled to the device's rate, the ratio nudged (at most 0.5%) to hold its target fill: 32 ms, a quarter more each time the loop's frames came late three times, 64 ms at most. `render_callback` is an `AudioRenderFn`. |
| `pad_profiles.hpp` | `PadMapper`: the application's actions from a `PadProfile` per pad family (byte 3 of the gamepad state, bridge 1.5), a `ControllerProfile` (keys, knob detents as pulses, BACK tap, hold for the menu, long hold to quit) and a `KeyboardProfile`. An action is held while any source holds it; changes reach an `InputSink`. The profile follows the pad plugged in. A second player takes a `PadMapper` of its own, fed the second pad's states only. |
| `hints.hpp` | Inputs and buttons named as printed: "Cross", "Create", "Push"... |
| `overlay.hpp` | `Overlay` (older; the UI kit replaces it): boxes and 8x8 text over the window's frame, restoring the GL state it changes; a frame with nothing drawn makes no GL call. `set_restore(false)` for a caller that sets all its state itself (no state read: for a guest each read is a round trip). `begin_pixels()` instead of `begin()`: the same boxes and text blended into an XRGB8888 picture drawn by the CPU (the NBT). |
| `pixel_convert.hpp` | `rgb1555_to_565`: a row of 0RGB1555 to RGB565, with NEON on the head unit. |
| `save_file.hpp` | Whole-file writes through a synced `.next` and a rename; bounded reads that do not follow links. |

Lay out each pad family's buttons by where they sit, so a game plays as on
its original controller: the south button is the bottom one on every pad.

## Libretro host — `libnbt-retro`, `nbt/retro/`

`retro::run(argc, argv, HostConfig)` runs one statically linked libretro
core as an NBT Manager application: the bridge's lifecycle (a health check
only reports ready), the window, sound, the controls by pad family, a game
list from the files folder (the last game focused), battery saves
(`<data>/saves/<game>.srm`, written when changed, at most every 10 s, and on
leaving), four save-state slots (`<data>/states/`), both written on a thread
of their own (`frontend::SaveWriter`: the head unit's disk can take seconds,
and the main loop keeps its heartbeat) and a pause menu (Resume,
Save state, Load state, Slot, Reset, Choose another game, Quit). The menu
opens with a pad's Guide button or its View and Menu together, the iDrive
MENU key or a BACK hold; a long BACK hold quits. A second pad (a package
declaring `--bridge 1.23`) is player 2 on libretro port 1, by its own
family's profile; it opens the menu too, and either pad moves the menus.

Its screens are the UI kit's ([ui.md](ui.md)), in NBT Manager's theme and
language: the game list, the pause menu over the dimmed game, the loading
screen, and over a game its notices and frame rate (only those parts drawn
over the picture). Its texts are in `retro/text` and the kit's fonts cover
them: an emulator needs no fonts or texts of its own. The log keeps them in
English. A health check draws an empty game list off screen and logs its
digest (`first frame`): the desktop's and the QNX 6.5 VM's must be equal.

A package that declares `companion` (bridge 1.11) also gets a page in the
phone app: the game list (a tap starts the game), and while one plays Pause
or Resume, Save state and Load state with the slot, Reset and Close game,
with the car's last notice. The car's menus follow what the phone does.

A core with several discs for a game (`SET_DISK_CONTROL_INTERFACE` or its
`_EXT` form, e.g. from an `.m3u` list) gets a "Disc: n of N" row after Slot:
choosing it opens the lid, puts in the next disc and closes the lid. The
core's system folder (BIOS files) is the data folder, or the files folder
with `HostConfig::system_in_files`, so users add BIOS files as they add
games. `--game NAME` starts that file of the files folder instead of
showing the list (VM runs, measurements); an unknown name shows the list.
The list ends with Quit (up from the first game).

While a game loads, the screen says "Loading <game>". A core hooked into by
its application (FinalBurn Neo's) can draw a bar there: `show_load_progress
(fraction)` from inside `retro_load_game`. The log gives the load's time and,
when the game closes, the core's time per frame (average, slowest).
`setting(key, fallback)` reads the application's setting as it is now, for a
core value picked by game (FinalBurn Neo's `cpu_clock` `auto`).

The list shows file names unless `HostConfig::describe` names the entries:
called for each file with the core initialised, it gives a label (an arcade
romset's title for `mslug.zip`) or leaves the entry out (a BIOS set); the list
is then in label order, and the label names the game in the pause menu and
the status. A core that asks for a rotation (`SET_ROTATION`, a game made for
a vertical screen) gets it; with `HostConfig::display_aspect` 0 the frame
takes the core's aspect ratio (its geometry's, as shown after the turn).

The front end's own settings: `aspect` (`4-3`, `pixel`, `full`), `filter`
(`sharp`, `smooth`, `nearest`), `sound`, `frameskip` (`off`, `auto`, `1`,
`2`: frames the core runs without drawing, for a core that asks with
`GET_AUDIO_VIDEO_ENABLE`; `auto` while the loop runs late), `show_fps`
(frames a second and the core's time per frame: near 16.7 ms, nothing to
spare), `debug_log`.
`VariableMap` entries feed core variables from other settings
(`CoreOptions`); a value the core does not list is never given to it. Cores
declare plain variables (`RETRO_ENVIRONMENT_SET_VARIABLES`): the host does not
answer `GET_CORE_OPTIONS_VERSION`. Software rendering only.

`tests/retro_app.cpp` is a complete small emulator application (with
`tests/fake_core.c` for a core).

## Helpers

- `nbt/app/completion.hpp`: `Completion`, a one-shot signal for worker completion.
  Check `valid()` before starting a worker. The worker calls `complete()` after
  its last use of shared resources; `wait(timeout_ms)` returns `kCompleted`,
  `kTimeout` or `kError`. Waits use one `CLOCK_MONOTONIC` deadline, including
  across spurious wakeups. `wait(0)` checks without blocking. Completion persists
  for later waits and wakes all current waiters. Supported in native programs
  and modules.

  ```cpp
  nbt::app::Completion finished; // owned alongside the worker's state
  // Worker: finished.complete(); return NULL;
  // Owner, after asking the worker to stop:
  if (finished.wait(1200) == nbt::app::Completion::kCompleted)
    pthread_join(worker, NULL);
  ```

  A timeout or error leaves the worker running: keep the completion and its
  shared resources alive. Cancellation, joining and any process-exit fallback
  belong to the caller. Destroy the completion only after all users have stopped.
- `nbt/app/clock.hpp`: `monotonic_ms()`.
- `nbt/app/parse.hpp`: `parse_int`, `parse_int_range`, `parse_bool`.
- `nbt/app/bridge.hpp`: `bridge_cap_has`, `bridge_status_sanitize`,
  `bridge_status_format`, `datagram_input_fd`.
- `nbt/app/version.hpp`: `NBT_APP_SDK_VERSION`.

## Head-up display and cluster (native bridge 1.25)

Request `--bridge 1.25 --bridge-optional hud`. Use one `nbt::app::Hud`
from `<nbt/app/hud.hpp>` in a user launch. Keep the primary display usable
when HUD output is unavailable. An optional capability still sets the
package minimum to bridge 1.25.

```cpp
using nbt::app::Hud;
Hud hud;
hud.init();

// On a 250 ms timer, with current values from the app
const unsigned supported = hud.features();
if (supported & Hud::Guidance)
  hud.guidance(Hud::Left, 350, "Station Road");

// On route end or exit
hud.clear();
```

Choose one current item per app. Manager selects the content across apps.
Methods return whether the nonblocking send succeeded. Only the car can
confirm where it appeared. Read `features()` regularly, including after
startup and route changes. Zero means no current offer. Each feature is
independent, so test bits individually.

| Bit | Call | Data |
| --- | --- | --- |
| `Hud::Text` | `hud.text("Now playing")` | One printable UTF-8 line, 1–96 bytes. The display can shorten it. |
| `Hud::Instruments` | `hud.instruments(3200, Hud::Third)` | 0–20000 RPM or -1 for absent. Park, Reverse, Neutral, First through Twelfth, or Unknown. Supply at least one value. |
| `Hud::Guidance` | `hud.guidance(Hud::Left, 350, "Station Road")` | Maneuver, 0–999999 metres and optional road name up to 96 UTF-8 bytes. |
| `Hud::Map` | `hud.map(pixels, sizeof pixels)` | A navigation image supplied by the app. 160 × 96 pixels, 3840 bytes, rows from top left. Four pixels per byte, high bits first. 0 black, 1 white, 2 cyan, 3 amber. |

Refresh live items two to five times per second. Repeat the latest map
while it remains valid. The driver skips identical images and waits for
the terminal to acknowledge segments. Clear promptly when data becomes
stale. Items expire after 1.2 seconds without renewal. Never send demo
values to the car. Avoid scrolling, animations and nonessential content.
Manager starts its bundled driver for the selected vehicle profile. Apps need no MOST
or SOME/IP permissions for this API. See Manager's `docs/hud-bridge.md`.

### Custom cluster graphics

Use a fresh canvas per frame. Coordinates are inclusive, from (0, 0)
through (159, 95). A frame holds up to 16 lines or filled rectangles.
Each operation returns false on overflow or invalid input. The colors
are Black, White, Cyan and Amber. Vector terminals use the closest
available palette roles, which can vary with the day/night setting.

```cpp
if (hud.features() & Hud::Graphics) {
  Hud::Canvas canvas;
  if (canvas.box(10, 52, 65, 65, Hud::Cyan) &&
      canvas.line(80, 46, 80, 70, Hud::White))
    hud.draw(canvas);
}
```

The navigation field is shared. Vehicle settings determine whether it
appears in the cluster or HUD. Manager queues the latest request per
app, rotates equal priorities and gives navigation precedence. Continue
refreshing while waiting. A successful send never guarantees display.
