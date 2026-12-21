// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <errno.h>
#include <limits.h>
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
    const auto result = gpu_.decode(data, size, pixels_);
    if (result == nvva::Decoder::AwaitIdr && code == kMdevPacket) return EAGAIN;
    if (result == nvva::Decoder::Frame)
      return window_.present_pixels(pixels_, width_, height_, width_ * 4) ? 0 : EIO;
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
    return window_.present_pixels(pixels_, width_, height_, width_ * 4) ? 0 : EIO;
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
  VideoEgl window_;
  nvva::Decoder gpu_;
  ISVCDecoder* decoder_;
  uint32_t* pixels_;
  int surface_, width_, height_;
};
}  // namespace app
}  // namespace nbt
