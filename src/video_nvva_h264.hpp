// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "video_h264.hpp"
#include <string.h>

namespace nbt {
namespace app {
namespace nvva {
// Private x86 libnmsdk ABI. The first word counts slices, not buffers.
struct Reference {
  void* surface;
  uint8_t long_term, top, bottom;
  int32_t order[2];
  uint16_t frame;
};
struct Picture {
  uint32_t slices, reserved;
  int32_t order[2];
  uint8_t reference;
  uint16_t frame;
  uint8_t field, bottom, refs, adaptive, constrained, weighted, bipred, progressive, transform;
  int8_t chroma, chroma2, qp;
  uint8_t l0, l1, frame_bits_minus4, poc_type, poc_bits_minus4, delta_zero, direct, entropy,
      present, deblock, redundant;
  uint8_t scaling[224];
  Reference dpb[16];
};
struct Buffer {
  const uint8_t* data;
  uint32_t size;
};
#ifdef __QNXNTO__
static_assert(sizeof(Buffer) == 8 && offsetof(Picture, dpb) == 0x10c && sizeof(Reference) == 20 &&
                  sizeof(Picture) == 0x24c,
              "NVVA x86 layout");
#endif

// Read only the RBSP header. Never unescape or rewrite the GPU's slice payload.
class Bits {
  const uint8_t* p;
  size_t left;
  unsigned zeros = 0, byte = 0, remaining = 0;

 public:
  bool ok = true;
  explicit Bits(const H264Nal& n) : p(n.data + 1), left(n.size - 1) {}
  unsigned read(unsigned count = 1) {
    unsigned value = 0;
    while (count--) {
      if (!remaining) {
        if (zeros == 2 && left && *p == 3) {
          ++p;
          --left;
          zeros = 0;
        }
        if (!left) {
          ok = false;
          return 0;
        }
        byte = *p++;
        --left;
        zeros = byte ? 0 : zeros + 1;
        remaining = 8;
      }
      value = (value << 1) | ((byte >> --remaining) & 1);
    }
    return value;
  }
  // PPS extensions precede the stop bit and its zero padding.
  bool more() const {
    if (!remaining) return left != 1 || *p != 0x80;
    return left || (byte & ((1u << remaining) - 1)) != (1u << (remaining - 1));
  }
  unsigned ue() {
    unsigned n = 0;
    while (!read()) {
      if (!ok || ++n > 16) {
        ok = false;
        return 0;
      }
    }
    return (1u << n) - 1 + read(n);
  }
  int se() {
    int v = ue();
    return v & 1 ? (v + 1) / 2 : -v / 2;
  }
};

// Progressive 8-bit 4:2:0 with sliding short-term references and no display reorder.
class Headers {
  bool sps = false, pps = false;
  unsigned sid = 0, pid = 0;
  unsigned profile = 0;

 public:
  Picture pic = {};
  bool sequence(Bits& b, unsigned w, unsigned h) {
    sps = pps = false;
    memset(&pic, 0, sizeof(pic));
    memset(pic.scaling, 16, sizeof(pic.scaling));
    profile = b.read(8);
    if (profile != 66 && profile != 77 && profile != 100) return false;
    b.read(16);
    sid = b.ue();
    // High profile with default scaling, no transform bypass.
    if (profile == 100 && (b.ue() != 1 || b.ue() || b.ue() || b.read(2))) return false;
    unsigned bits = b.ue();
    unsigned poc = b.ue();
    if (sid > 31 || bits > 12 || (poc != 0 && poc != 2)) return false;
    if (!poc) {
      unsigned count = b.ue();
      if (count > 12) return false;
      pic.poc_bits_minus4 = count;
    }
    pic.frame_bits_minus4 = bits;
    pic.poc_type = poc;
    unsigned refs = b.ue();
    if (!refs || refs > 4 || b.read() || b.ue() * 16 + 16 != w || b.ue() * 16 + 16 != h ||
        !b.read())
      return false;
    pic.refs = refs;
    pic.progressive = 1;
    pic.direct = b.read();
    if (b.read()) return false;  // cropping
    sps = b.ok;
    return sps;
  }
  bool parameters(Bits& b) {
    pps = false;
    pid = b.ue();
    if (!sps || pid > 255 || b.ue() != sid) return false;
    pic.entropy = b.read();
    if ((profile == 66 && pic.entropy) || b.read() || b.ue()) return false;
    unsigned l0 = b.ue(), l1 = b.ue();
    if (l0 >= pic.refs || l1 > 31 || b.read(3)) return false;
    pic.l0 = l0;
    pic.l1 = l1;
    int qp = b.se();
    b.se();
    int chroma = b.se();
    if (qp < -26 || qp > 25 || chroma < -12 || chroma > 12) return false;
    pic.qp = qp;
    pic.chroma = pic.chroma2 = chroma;
    pic.deblock = b.read();
    pic.constrained = b.read();
    if (b.read()) return false;
    pic.transform = 0;
    if (b.more()) {
      if (profile != 100) return false;
      pic.transform = b.read();
      if (b.read()) return false;
      int second = b.se();
      if (second < -12 || second > 12) return false;
      pic.chroma2 = second;
    }
    if (!b.read()) return false;
    pps = b.ok;
    return pps;
  }
  bool parse(const uint8_t* data, size_t size, unsigned w, unsigned h, Buffer& out) {
    size_t at = 0;
    H264Nal n;
    pic.slices = 0;
    unsigned last = 0;
    bool idr = false;
    while (h264_next_nal(data, size, &at, &n)) {
      if (!n.size || (n.data[0] & 128)) return false;
      Bits b(n);
      if (n.type == kNalSps) {
        if (pic.slices || !sequence(b, w, h)) return false;
        continue;
      }
      if (n.type == kNalPps) {
        if (pic.slices || !parameters(b)) return false;
        continue;
      }
      if (n.type == 6 || n.type == 9 || n.type == 12) {
        if (pic.slices) return false;
        continue;
      }
      if (!pps || (n.type != kNalIdr && n.type != kNalSlice) || !(n.data[0] & 96)) return false;
      bool key = n.type == kNalIdr;
      unsigned first = b.ue(), kind = b.ue();
      if (kind > 9 || kind % 5 != (key ? 2u : 0u) || b.ue() != pid) return false;
      unsigned bits = pic.frame_bits_minus4 + 4;
      unsigned frame = b.read(bits);
      if (key && (frame || b.ue() > 65535)) return false;
      // Track POC MSB wrap from the last short-term reference. Reject
      // backwards presentation and missing references before submission.
      int64_t previous = key ? 0 : pic.dpb[0].order[0];
      int64_t order = key ? 0 : previous + 2;
      if (!pic.poc_type) {
        unsigned count = pic.poc_bits_minus4 + 4;
        int range = 1 << count;
        int lsb = b.read(count);
        int delta = lsb - static_cast<int>(previous % range);
        if (delta <= -range / 2) delta += range;
        if (delta > range / 2) delta -= range;
        order = key ? lsb : previous + delta;
      }
      if ((!key && order <= previous) || order > INT32_MAX) return false;
      if (key) {
        b.read();
        if (b.read()) return false;  // long term
      } else {
        if (!pic.dpb[0].surface || frame != ((pic.dpb[0].frame + 1u) & ((1u << bits) - 1)))
          return false;
        unsigned active = b.read() ? b.ue() : pic.l0;
        if (active >= pic.refs || !pic.dpb[active].surface || b.read() || b.read()) return false;
      }
      if (!key && pic.entropy && b.ue() > 2) return false;
      int qp = 26 + pic.qp + b.se();
      if (qp < 0 || qp > 51) return false;
      if (pic.deblock) {
        unsigned mode = b.ue();
        if (mode > 2) return false;
        if (mode != 1) {
          for (int i = 0; i < 2; ++i) {
            int offset = b.se();
            if (offset < -6 || offset > 6) return false;
          }
        }
      }
      if (!b.ok || first >= w * h / 256 || ++pic.slices > 128) return false;
      if (pic.slices == 1) {
        if (first) return false;
        idr = key;
        if (key) memset(pic.dpb, 0, sizeof(pic.dpb));

        pic.order[0] = pic.order[1] = static_cast<int32_t>(order);
        pic.reference = 1;
        pic.frame = frame;
        out.data = n.data - 3;
        out.size = static_cast<uint32_t>(data + size - out.data);
      } else if (first <= last || key != idr || frame != pic.frame || order != pic.order[0])
        return false;
      last = first;
    }
    return true;
  }
  void remember(void* surface) {
    for (int i = pic.refs - 1; i > 0; --i) pic.dpb[i] = pic.dpb[i - 1];
    pic.dpb[0] = {surface, 0, 1, 2, {pic.order[0], pic.order[1]}, pic.frame};
  }
};
}  // namespace nvva
}  // namespace app
}  // namespace nbt
