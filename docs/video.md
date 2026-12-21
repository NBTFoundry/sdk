<!-- SPDX-License-Identifier: MPL-2.0 -->
# Video decoding

`nbt/app/video_decoder.hpp`: H.264 to the panel through the SDK video
backend, for live sources (a phone's projection, a camera) and files.

```cpp
nbt::app::VideoDecoder video;
const nbt::app::VideoStream stream = {1280, 720, 60};          // the SPS's size, its rate
const nbt::app::VideoPlacement where = {lifecycle.surface_id(), 0, 0, nbt::app::kVideoFit, NULL};  // 0 x 0: the panel
if (!video.open(stream, where)) { /* no decoder here: say so */ }
// for each access unit received (Annex B, start codes):
switch (video.decode(au, size)) {
  case nbt::app::VideoDecoder::kDecoded: break;
  case nbt::app::VideoDecoder::kSkipped:                       // waiting for an IDR
  case nbt::app::VideoDecoder::kBusy: if (video.wants_keyframe()) ask_source_for_idr(); break;
  case nbt::app::VideoDecoder::kFailed: video.open(stream, where); break;
}
```

<a id="original-nbt"></a>

## NBT

A program that decodes video links `$(NBT_SDK_H264_QNX_LIBS)` (OpenH264) after
the SDK libraries; building it needs NASM and the OpenH264 submodule. Apps
without `VideoDecoder` need neither. Read
`nbt::app::projection` in `nbt/app/projection.hpp` before selecting a mode.
Its `wireless_direct` and `wireless_hotspot` name the wireless transports:
the NBT has no Wi-Fi Direct, and its access point is
`kWirelessOptIn` (experimental: only the user's explicit choice, never a
default). `wireless` stays for older callers: an automatic choice may go
wireless.
The software decoder accepts up to 800×480 at 30 fps. It presents centred
frames on a private KD window. Window groups and cropping require Screen.
Use the surface granted by Manager. A picture-only panel has zero overlay
and bar ids. Manager owns camera preemption and visibility.

Run `make test-software-video` or `make vm-software-video QNX_CPU=x86`.
Both use the real decoder and replace the display. For the physical panel,
`make video-probe-qnx QNX_CPU=x86` builds the audio/video test application.
Include the OpenH264 license with programs that link this decoder.

### Experimental offscreen NVIDIA decode

VideoDecoder tries NVVA by default for 800×480 streams. Set
`NBT_VIDEO_NVVA=0` before opening the decoder to force OpenH264.
If the firmware library is missing or initialization fails, playback starts
in software. The display worker loads `libnmsdk.so`, requests five offscreen surfaces,
reads NV12 back and converts to XRGB on the CPU for the same KD window.
Look for `NVVA first frame read back` and check the actual picture and colours.
The CPU converts each 2×2 block directly from NV12, sharing its chroma terms.
This avoids a 192,000-byte planar scratch buffer and a separate chroma pass.
The driver still transfers one full frame per picture. The first, every 300th
and the final presentation report cumulative counts and mean time in decode
(including readback and RGB conversion) and presentation. Peak total covers
both stages for one frame and excludes queue time.

The accelerated subset is 800×480 progressive 8-bit 4:2:0 Baseline, Main
or High with default scaling, picture order type 0 or 2, CAVLC or CABAC,
IDR and reference P slices with up to four sliding short-term references,
no weighted prediction, reordering or adaptive marking, and access units up to 256 KiB. Unsupported
headers and reported driver errors switch the session to OpenH264. A lost
reference requires a fresh IDR. The host test also exercises this route with
a mock driver. The firmware ABI, colour order, throughput, and camera
coexistence still require physical validation. A driver hang or process
fault cannot be recovered by the in-process fallback.

<a id="how-it-works-on-evo"></a>

## How it works on NBT EVO

- **The head unit's own pipeline.** An mm-renderer context of the program,
  built as iDrive's CarPlay builds its own (NBT Manager's
  `docs/head-unit-interfaces.md`, "Video decoding"): the H.264 decoder on
  the IVA-HD accelerator, its pictures written straight into a Screen window
  on the program's LayerManager surface. No picture passes through the
  program; the client libraries are the car's, opened at run time.
- **A channel of its own.** The access units go to the pipeline's push input
  as QNX messages on `/dev/name/local/nbt-video-<pid>-<n>`. Nothing is
  shared with CarPlay's `mdev`.
- **The caller never waits on the head unit.** The input answers a send only
  once it has queued the record, and a stalled input holds a send for
  seconds (it releases one only when it gets to it): `decode()` copies the
  access unit into a ring of six reused buffers and returns; the decoder's
  own thread sends them. A full ring is `kBusy`.
- **Live video.** Each picture is shown as it is decoded (the decoder's
  low-latency mode, no prefetch, no cadence or media clock in the writer,
  which posts each picture as it comes);
  the input holds at most 8 pictures. After 100 ms (`set_send_timeout_ms`)
  a send asks the input to give it up: an access unit not taken in time is
  dropped, and every following one until the next IDR picture, so no damaged
  picture is shown and no delay builds up.
- **Normal speed before the input.** The context's speed is set to 1000
  before the input is attached: at 0 the input stays buffering, taking
  records until its queue is full and never playing them (car, video-probe
  0.0.1). mm-renderer's events (state, speed, errors) and the screen
  writer's window joining the group go to the log.
- **Parameter sets** from the stream or `set_parameter_sets()` go to the
  decoder as its configuration, and in front of an IDR picture that lacks
  them.

## Memory

- At most 1920x1088; `open()` refuses larger streams.
- On the head unit `open()` also refuses a stream when free memory (the size
  of `/proc` on QNX) is below `video_memory_needed()`: eight pictures plus
  16 MiB (1080p about 40 MiB, 720p 27 MiB, 800x480 20 MiB). Converted or
  busy units can have less.
- `video_fits(stream)` asks first: pick a smaller size from the source when
  it says no. The log line `video: decoding …` names the free memory.
- Tests: `NBT_VIDEO_FREE_MB` sets the free memory.

## Placement

The window takes the surface's number as its id: LayerManager shows it where
the surface is placed. A shown application's surface (`NBT_SURFACE`) is
placed by the manager; an application that holds iDrive places its own. The
decoder's window is the surface's only content: draw controls on another
surface, or make the window yourself.

**Your own window** (`VideoPlacement::group`): a window you made on the
surface, its size given, a group created on it and posted once, before
`open()`. The pictures join that group over your window, which shows where
they are not; your overlay windows in the group (a volume bar) stay yours.
Close the decoder before the window. NBT-AAD's Android Auto window works
this way (nf-android-auto, seam S7).

`VideoPlacement::fit` says how the picture fills the window, given to the
screen writer as its destination rectangle (`video_destination()`):

- `kVideoStretch` (0, the default): the whole window, the picture's shape lost.
- `kVideoFit`: the whole picture, its shape kept, centred; the group window is
  opaque black beside it (800x480 on the 1440x540 panel: 900x540 at 270,0).
- `kVideoCover`: the whole window, its shape kept; what lies beyond the
  window's right and bottom edges is cut. For a source that draws into the
  top left of a larger canvas: Android Auto's 1280x720 with margins covers
  1440x540 as 1440x810, its top 480 rows shown.

## Tests

- Desktop: `NBT_VIDEO_CAPTURE=<file>` writes the records the head unit would
  get (`tests/video_test.cpp`: the parser, the wait for an IDR picture,
  parameter sets, a real x264 stream).
- QNX 6.5 VM: `make vm-video`, the input channel against a fake streamer
  (records whole, a stalled streamer, a gone one).
- Car: `make video-probe-qnx`, ffmpeg's A/V sync test looped, its pictures
  through the decoder and its sound through `AudioPcm` from one start time
  (NBT Manager's `docs/bench-checklist.md`, "Video decoding").
