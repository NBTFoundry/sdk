// SPDX-License-Identifier: MPL-2.0
/* A QR code (byte mode, error correction M, versions 1 to 10: up to 213
 * bytes), drawn black on white into a frame, as NBT Manager shows a pairing
 * link; a Page shows one at its right (Page::qr). No LVGL. */
#ifndef NBT_UI_QR_HPP
#define NBT_UI_QR_HPP

#include <stddef.h>
#include <stdint.h>

#include "nbt/ui/frame.hpp"

namespace nbt {
namespace ui {

static const unsigned kQrMaxVersion = 10;
static const unsigned kQrMaxSize = 17 + 4 * kQrMaxVersion;
static const unsigned kQrQuiet = 4;  // white modules around the code

class QrCode {
 public:
  QrCode();
  ~QrCode();

  /* Encodes `length` bytes; `mask` 0-7, or -1 for the best. False when too
   * long. */
  bool encode(const unsigned char* data, size_t length, int mask = -1);
  bool encode(const char* text);
  void clear();

  bool empty() const { return size_ == 0; }
  unsigned size() const { return size_; }  // modules per side, without the quiet zone
  bool dark(unsigned x, unsigned y) const;
  /* A digest of the modules: the same code, the same key. */
  uint32_t key() const { return key_; }
  /* Draws the code with its quiet zone at (x, y), `scale` pixels a module:
   * (size() + 2 * kQrQuiet) * scale pixels a side. False when it does not
   * fit. */
  bool render(Frame& frame, size_t x, size_t y, size_t scale) const;

  unsigned version_;
  unsigned size_;
  unsigned mask_;
  uint32_t key_;
  unsigned char modules_[kQrMaxSize][kQrMaxSize];

 private:
  QrCode(const QrCode&);
  QrCode& operator=(const QrCode&);
};

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_QR_HPP
