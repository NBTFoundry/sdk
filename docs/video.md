<!-- SPDX-License-Identifier: MPL-2.0 -->
# Video decoding

`nbt/app/video_decoder.hpp`: H.264 to the panel through the head unit's video
accelerator, for live sources (a phone's projection, a camera) and files.

```cpp
nbt::app::VideoDecoder video;
const nbt::app::VideoStream stream = {1280, 720, 60};          // the SPS's size, its rate
const nbt::app::VideoPlacement where = {lifecycle.surface_id(), 0, 0};  // 0 x 0: the panel
if (!video.open(stream, where)) { /* no decoder here: say so */ }
// for each access unit received (Annex B, start codes):
switch (video.decode(au, size)) {
  case nbt::app::VideoDecoder::kDecoded: break;
  case nbt::app::VideoDecoder::kSkipped:                       // waiting for an IDR
  case nbt::app::VideoDecoder::kBusy: if (video.wants_keyframe()) ask_source_for_idr(); break;
  case nbt::app::VideoDecoder::kFailed: video.open(stream, where); break;
}
```

## How it works

- **The head unit's own pipeline.** An mm-renderer context of the program,
  built as iDrive's CarPlay builds its own (NBT Manager's
  `docs/head-unit-interfaces.md`, "Video decoding"): the H.264 decoder on
  the IVA-HD accelerator, its pictures written straight into a Screen window
  on the program's LayerManager surface. No picture passes through the
  program; the client libraries are the car's, opened at run time.
- **A channel of its own.** The access units go to the pipeline's push input
  as QNX messages on `/dev/name/local/nbt-video-<pid>-<n>`, from the
  caller's buffer (no copy). Nothing is shared with CarPlay's `mdev`.
- **Live video.** Each picture is shown as it is decoded (the decoder's
  low-latency mode, no prefetch, no cadence or media clock in the writer);
  the input holds at most 8 pictures. A send waits at most 100 ms
  (`set_send_timeout_ms`): an access unit not taken in time is dropped, and
  every following one until the next IDR picture, so no damaged picture is
  shown and no delay builds up.
- **Parameter sets** from the stream or `set_parameter_sets()` go to the
  decoder as its configuration, and in front of an IDR picture that lacks
  them (the same message, still no copy of the picture).

## Placement

The window takes the surface's number as its id: LayerManager shows it where
the surface is placed. A shown application's surface (`NBT_SURFACE`) is
placed by the manager; an application that holds iDrive places its own. The
decoder's window is the surface's only content: draw controls on another
surface.

## Tests

- Desktop: `NBT_VIDEO_CAPTURE=<file>` writes the records the head unit would
  get (`tests/video_test.cpp`: the parser, the wait for an IDR picture,
  parameter sets, a real x264 stream).
- QNX 6.5 VM: `make vm-video`, the input channel against a fake streamer
  (records whole, a stalled streamer, a gone one).
- Car: `make video-probe-qnx`, ffmpeg's A/V sync test looped, its pictures
  through the decoder and its sound through `AudioPcm` from one start time
  (NBT Manager's `docs/bench-checklist.md`, "Video decoding").
