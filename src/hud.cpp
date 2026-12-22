// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/hud.hpp"
#include "nbt/app/clock.hpp"
#include <stdlib.h>
#include <sys/socket.h>
#include <fcntl.h>
namespace nbt {
namespace app {
bool Hud::init(int fd) {
  features_ = nbt_hud_frame();
  fd_ = -1;
  if (fd < 0) {
    const char* value = getenv("NBT_HUD_FD");
    if (!value || strcmp(value, "21")) return false;
    fd = 21;
  }
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || !(flags & O_NONBLOCK)) return false;
  fd_ = fd;
  return true;
}
unsigned Hud::features() {
  if (fd_ < 0) return 0;
  for (unsigned i = 0; i < 32; i++) {
    char buf[sizeof(features_) + 1];
    const ssize_t n = recv(fd_, buf, sizeof(buf), 0);
    if (n < 0) break;
    if (n == static_cast<ssize_t>(sizeof(features_))) memcpy(&features_, buf, sizeof(features_));
  }
  return features_.kind == NBT_HUD_FEATURES && nbt_hud_valid(features_, monotonic_ms())
             ? features_.detail
             : 0;
}
bool Hud::send_frame(nbt_hud_frame f, const char* s) {
  if (fd_ < 0 || !s) return false;
  size_t n = 0;
  while (n < sizeof(f.label) && s[n]) ++n;
  if (n == sizeof(f.label)) return false;
  memcpy(f.label, s, n);
  return nbt_hud_valid(f, monotonic_ms()) &&
         send(fd_, &f, sizeof(f), 0) == static_cast<ssize_t>(sizeof(f));
}
bool Hud::text(const char* line) {
  return send_frame(nbt_hud_make(NBT_HUD_TEXT, monotonic_ms()), line);
}
bool Hud::instruments(int rpm, Gear gear) {
  if (rpm < -1 || gear < Unknown || gear > Twelfth) return false;
  return send_frame(nbt_hud_make(NBT_HUD_DRIVE, monotonic_ms(), static_cast<uint32_t>(rpm), gear),
                    "");
}
bool Hud::guidance(Turn turn, unsigned metres, const char* road) {
  if (turn < Depart || turn > Destination) return false;
  return send_frame(nbt_hud_make(NBT_HUD_TURN, monotonic_ms(), metres, turn), road);
}
bool Hud::map(const uint8_t* pixels, size_t bytes) {
  if (!pixels || bytes != NBT_HUD_BYTES || !(features() & Map)) return false;
  nbt_hud_packet packet;
  packet.frame = nbt_hud_make(NBT_HUD_IMAGE, monotonic_ms());
  memcpy(packet.pixels, pixels, bytes);
  return send(fd_, &packet, sizeof(packet), 0) == static_cast<ssize_t>(sizeof(packet));
}
bool Hud::Canvas::add(unsigned x, unsigned y, unsigned a, unsigned b, Color c, bool fill) {
  if (x >= 160 || a >= 160 || y >= 96 || b >= 96 || c < Black || c > Amber || data_.detail >= 16)
    return false;
  const unsigned values[] = {x, y, a, b, static_cast<unsigned>(c), fill};
  for (unsigned i = 0; i < 6; i++) data_.label[6 * data_.detail + i] = static_cast<char>(values[i]);
  ++data_.detail;
  return true;
}
bool Hud::Canvas::line(unsigned x, unsigned y, unsigned a, unsigned b, Color c) {
  return add(x, y, a, b, c, false);
}
bool Hud::Canvas::box(unsigned x, unsigned y, unsigned a, unsigned b, Color c) {
  return add(x, y, a, b, c, true);
}
bool Hud::draw(const Canvas& canvas) {
  if (!canvas.data_.detail || !(features() & Graphics)) return false;
  nbt_hud_frame f = nbt_hud_make(NBT_HUD_DRAW, monotonic_ms(), 0, canvas.data_.detail);
  memcpy(f.label, canvas.data_.label, sizeof(f.label));
  return send(fd_, &f, sizeof(f), 0) == sizeof(f);
}
bool Hud::clear() {
  return send_frame(nbt_hud_make(NBT_HUD_CLEAR, monotonic_ms()), "");
}
}  // namespace app
}  // namespace nbt
