// SPDX-License-Identifier: MPL-2.0
// The car's CarPlay configuration (docs/api.md, "Car profile").
#include "nbt/app/car_profile.hpp"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace nbt {
namespace app {

namespace {

const char* const kPaths[] = {"/var/opt/conn/carplay/carplay.ini",
                              "/fs/sda1/opt/conn/carplay/carplay.ini"};
const size_t kFileMax = 8192;

bool space(char c) {
  return c == ' ' || c == '\t' || c == '\r';
}

/* [begin, end) without surrounding blanks. */
void trim(const char** begin, const char** end) {
  while (*begin < *end && space(**begin)) ++*begin;
  while (*end > *begin && space((*end)[-1])) --*end;
}

void put(char* out, size_t room, const char* begin, const char* end) {
  if (out[0]) return; /* the first one counts */
  const size_t n = static_cast<size_t>(end - begin);
  if (n == 0 || n >= room) return;
  memcpy(out, begin, n);
  out[n] = '\0';
}

bool is(const char* begin, const char* end, const char* word) {
  const size_t n = strlen(word);
  return static_cast<size_t>(end - begin) == n && memcmp(begin, word, n) == 0;
}

/* "Path:/opt/conn/data/carplay/OEM_RR.png;Width:120" or a plain path: the
 * file name of the first ".png". */
void logo_file(const char* begin, const char* end, char* out, size_t room) {
  for (const char* p = begin; p + 4 <= end; ++p) {
    if (memcmp(p, ".png", 4) != 0) continue;
    const char* start = p;
    while (start > begin && start[-1] != '/' && start[-1] != ':' && start[-1] != ';') --start;
    put(out, room, start, p + 4);
    return;
  }
}

int number(const char* begin, const char* end) {
  char text[12];
  const size_t n = static_cast<size_t>(end - begin);
  if (n == 0 || n >= sizeof(text)) return 0;
  memcpy(text, begin, n);
  text[n] = '\0';
  const int v = atoi(text);
  return v > 0 && v <= 8192 ? v : 0;
}

}  // namespace

void parse_car_profile(const char* text, size_t size, CarProfile* out) {
  memset(out, 0, sizeof(*out));
  enum { kOther, kGeneral, kScreen } section = kOther;
  unsigned screens = 0;
  for (size_t at = 0; at < size;) {
    const char* begin = text + at;
    const char* nl = static_cast<const char*>(memchr(begin, '\n', size - at));
    const char* end = nl ? nl : text + size;
    at = static_cast<size_t>(end - text) + 1;
    trim(&begin, &end);
    if (begin == end) continue;
    if (*begin == '#') {
      static const char kCoded[] = "#Coded is:";
      if (static_cast<size_t>(end - begin) >= sizeof(kCoded) - 1 &&
          memcmp(begin, kCoded, sizeof(kCoded) - 1) == 0) {
        const char* v = begin + sizeof(kCoded) - 1;
        trim(&v, &end);
        put(out->coding, sizeof(out->coding), v, end);
      }
      continue;
    }
    if (*begin == '[') {
      section = is(begin, end, "[General]")  ? kGeneral
                : is(begin, end, "[Screen]") ? kScreen
                                             : kOther;
      if (section == kScreen) ++screens;
      continue;
    }
    const char* eq = static_cast<const char*>(memchr(begin, '=', static_cast<size_t>(end - begin)));
    if (!eq) continue;
    const char* key_end = eq;
    const char* value = eq + 1;
    const char* key = begin;
    trim(&key, &key_end);
    trim(&value, &end);
    if (is(key, key_end, "OEMIcon") || is(key, key_end, "OEMIconSet")) {
      logo_file(value, end, out->logo, sizeof(out->logo));
    } else if (section == kGeneral && is(key, key_end, "Manufacturer")) {
      put(out->manufacturer, sizeof(out->manufacturer), value, end);
    } else if (section == kGeneral && is(key, key_end, "Model")) {
      put(out->model, sizeof(out->model), value, end);
    } else if (section == kScreen && screens == 1 && is(key, key_end, "Width")) {
      out->width = number(value, end);
    } else if (section == kScreen && screens == 1 && is(key, key_end, "Height")) {
      out->height = number(value, end);
    }
  }
}

bool read_car_profile(CarProfile* out, const char* path) {
  memset(out, 0, sizeof(*out));
  const char* const* paths = path ? &path : kPaths;
  const size_t count = path ? 1 : sizeof(kPaths) / sizeof(kPaths[0]);
  char* text = static_cast<char*>(malloc(kFileMax));
  if (!text) return false;
  bool found = false;
  for (size_t i = 0; i < count && !found; ++i) {
    const int fd = open(paths[i], O_RDONLY);
    if (fd < 0) continue;
    size_t used = 0;
    for (;;) {
      const ssize_t n = read(fd, text + used, kFileMax - used);
      if (n <= 0) break;
      used += static_cast<size_t>(n);
      if (used == kFileMax) break;
    }
    close(fd);
    parse_car_profile(text, used, out);
    snprintf(out->path, sizeof(out->path), "%s", paths[i]);
    found = true;
  }
  free(text);
  return found;
}

}  // namespace app
}  // namespace nbt
