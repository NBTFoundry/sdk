// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <errno.h>
#include <limits.h>
#include <time.h>
#include <new>
#include "nbt/app/video_decoder.hpp"
#include "video_mdev.hpp"
#include "nbt/app/video.hpp"
#include "video_i420.hpp"
#include "video_nvva.hpp"

namespace nbt {
namespace app {

// Owned by the same bounded worker as the hardware pipeline.
class SoftwareVideo {
 public:
  SoftwareVideo() : decoder_(NULL), pixels_(NULL), surface_(0), width_(0), height_(0) {}
  ~SoftwareVideo() { close(); }

  bool configure(const VideoStream& stream, const VideoPlacement& where) {
    if (stream.width > 800 || stream.height > 480 || stream.fps > 30) return false;
    surface_ = where.surface;
    width_ = stream.width;
    height_ = stream.height;
    pixels_ = new (std::nothrow) uint32_t[width_ * height_];
    if (!pixels_ || WelsCreateDecoder(&decoder_) || !decoder_) return false;
    SDecodingParam params = {};
    params.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
    params.eEcActiveIdc = ERROR_CON_DISABLE;
    return decoder_->Initialize(&params) == 0;
  }

  bool start() {
    if (!window_.init(surface_, NULL)) return false;
    gpu_.start(width_, height_);
    return true;
  }
  void interrupt() {}  // KD has its own deadline.
  void events() {}
  void finish() {
    if (frames_) report();
    gpu_.close();
    window_.shutdown();
  }

  int send(MdevCode code, const uint8_t* data, size_t size, unsigned) {
    if (code == kMdevReset || code == kMdevFormat) return 0;
    if (code == kMdevPacket) {
      if (size <= sizeof(uint64_t)) return EINVAL;
      data += sizeof(uint64_t);
      size -= sizeof(uint64_t);
    }
    if (!size || size > INT_MAX) return EINVAL;
    const uint64_t begin = micros();
    const auto result = gpu_.decode(data, size, pixels_);
    if (result == nvva::Decoder::AwaitIdr && code == kMdevPacket) return EAGAIN;
    if (result == nvva::Decoder::Frame) return present(begin, true);
    if (result == nvva::Decoder::Config && code != kMdevConfig) return 0;
    uint8_t* planes[3] = {};
    SBufferInfo info = {};
    const int status = decoder_->DecodeFrameNoDelay(data, static_cast<int>(size), planes, &info);
    if (status != dsErrorFree) return EAGAIN;
    if (!info.iBufferStatus) return 0;
    const auto& picture = info.UsrData.sSystemBuffer;
    if (picture.iWidth != width_ || picture.iHeight != height_ || !planes[0] || !planes[1] ||
        !planes[2])
      return EINVAL;
    to_xrgb(info, planes, pixels_);
    return present(begin, false);
  }

  void close() {
    if (decoder_) {
      decoder_->Uninitialize();
      WelsDestroyDecoder(decoder_);
      decoder_ = NULL;
    }
    delete[] pixels_;
    pixels_ = NULL;
  }

 private:
  unsigned frames_ = 0, gpu_frames_ = 0;
  uint64_t decode_us_ = 0, present_us_ = 0, peak_us_ = 0;
  static uint64_t micros() {
    struct timespec ts = {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
  }
  void report() const {
    log_info(
        "video: presented=%u NVVA=%u OpenH264=%u mean decode+RGB=%llu us display=%llu us peak "
        "total=%llu us",
        frames_, gpu_frames_, frames_ - gpu_frames_,
        static_cast<unsigned long long>(decode_us_ / frames_),
        static_cast<unsigned long long>(present_us_ / frames_),
        static_cast<unsigned long long>(peak_us_));
  }
  int present(uint64_t begin, bool gpu) {
    const uint64_t ready = micros();
    if (!window_.present_pixels(pixels_, width_, height_, width_ * 4)) {
      log_info("video: private window presentation failed");
      return EIO;
    }
    const uint64_t end = micros();
    ++frames_;
    if (gpu) ++gpu_frames_;
    decode_us_ += ready - begin;
    present_us_ += end - ready;
    if (end - begin > peak_us_) peak_us_ = end - begin;
    if (frames_ == 1 || frames_ % 300 == 0) report();
    return 0;
  }
  VideoEgl window_;
  nvva::Decoder gpu_;
  ISVCDecoder* decoder_;
  uint32_t* pixels_;
  int surface_, width_, height_;
};
}  // namespace app
}  // namespace nbt
