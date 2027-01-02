// SPDX-License-Identifier: MPL-2.0
/* The UI kit's gallery: every piece of a page drawn in each theme, at each
 * density and in the languages asked, one digest line per picture (docs/ui.md,
 * "Testing"). The same digests on the desktop and in the QNX 6.5 VM show that
 * the car draws what the desktop does.
 *
 *   ui-gallery [--out DIR] [--lang en,ja] [--theme bmw,mini,supra,sport]
 *              [--size 800x480,1440x540] [--only NAME]
 *
 * With --out, each picture is also written as DIR/NAME-THEME-WxH-LANG.ppm. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nbt/ui/motion.hpp"
#include "ui_pages.hpp"

using namespace nbt::ui;
using nbt::ui::test::Gallery;
using nbt::ui::test::kPageCount;
using nbt::ui::test::kPages;

namespace {

struct Size {
  size_t width, height;
};
bool write_ppm(const char* path, const Frame& f) {
  FILE* out = fopen(path, "wb");
  if (!out) return false;
  fprintf(out, "P6\n%u %u\n255\n", static_cast<unsigned>(f.width), static_cast<unsigned>(f.height));
  for (size_t y = 0; y < f.height; ++y) {
    const unsigned char* row = f.pixels + y * f.stride;
    for (size_t x = 0; x < f.width; ++x) {
      const unsigned char rgb[3] = {row[x * 4 + 2], row[x * 4 + 1], row[x * 4]};
      fwrite(rgb, 1, 3, out);
    }
  }
  return fclose(out) == 0;
}

bool listed(const char* list, const char* name) {
  const size_t n = strlen(name);
  for (const char* p = list; p && *p;) {
    const char* end = strchr(p, ',');
    const size_t len = end ? static_cast<size_t>(end - p) : strlen(p);
    if (len == n && !strncmp(p, name, n)) return true;
    p = end ? end + 1 : NULL;
  }
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  const char* out = NULL;
  const char* langs = "en,ja";
  const char* themes = "bmw,mini,supra,sport";
  const char* sizes = "800x480,1440x540";
  const char* only = NULL;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!strcmp(argv[i], "--out")) out = argv[i + 1];
    else if (!strcmp(argv[i], "--lang")) langs = argv[i + 1];
    else if (!strcmp(argv[i], "--theme")) themes = argv[i + 1];
    else if (!strcmp(argv[i], "--size")) sizes = argv[i + 1];
    else if (!strcmp(argv[i], "--only")) only = argv[i + 1];
    else {
      fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }
  Gallery g;
  int failures = 0;
  set_motion(false);  // every picture at rest
  const Size all_sizes[] = {{800, 480}, {1280, 480}, {1440, 540}};
  for (size_t si = 0; si < sizeof(all_sizes) / sizeof(all_sizes[0]); ++si) {
    const Size size = all_sizes[si];
    char size_name[32];
    snprintf(size_name, sizeof(size_name), "%ux%u", static_cast<unsigned>(size.width),
             static_cast<unsigned>(size.height));
    if (!listed(sizes, size_name)) continue;
    Frame frame;
    frame.width = size.width;
    frame.height = size.height;
    frame.stride = size.width * 4;
    frame.pixels = static_cast<unsigned char*>(calloc(frame.stride, frame.height));
    if (!frame.pixels) return 1;
    for (unsigned t = 0; t < kThemes; ++t) {
      if (!listed(themes, theme_code(static_cast<Theme>(t)))) continue;
      for (unsigned l = 0; l < kLanguages; ++l) {
        const Language language = static_cast<Language>(l);
        if (!listed(langs, language_code(language))) continue;
        set_language(language);
        g.fill();
        PageRenderer renderer;
        for (size_t n = 0; n < kPageCount; ++n) {
          if (only && strcmp(only, kPages[n])) continue;
          Page p;
          g.page(kPages[n], p);
          p.theme = static_cast<int>(t);
          memset(frame.pixels, 0, frame.stride * frame.height);
          renderer.invalidate();
          renderer.animate(p, 0);
          if (!renderer.render(p, frame)) {
            printf("%s-%s-%s-%s FAILED\n", kPages[n], theme_code(static_cast<Theme>(t)), size_name,
                   language_code(language));
            ++failures;
            continue;
          }
          char name[128];
          snprintf(name, sizeof(name), "%s-%s-%s-%s", kPages[n], theme_code(static_cast<Theme>(t)),
                   size_name, language_code(language));
          printf("%s %08x\n", name, frame.digest());
          if (out) {
            char path[512];
            snprintf(path, sizeof(path), "%s/%s.ppm", out, name);
            if (!write_ppm(path, frame)) {
              fprintf(stderr, "cannot write %s\n", path);
              ++failures;
            }
          }
        }
      }
    }
    free(frame.pixels);
  }
  return failures ? 1 : 0;
}
