// SPDX-License-Identifier: MPL-2.0
/* What the libretro host shows, on the SDK's UI kit (docs/ui.md) in NBT
 * Manager's look and language: the game list, the pause menu over the game
 * (dimmed), the loading screen, and over a running game its notices and
 * frame rate (only those parts are drawn over it). On the original NBT the
 * CPU puts them together (ui::Window::present_over). */
#include <stdio.h>
#include <string.h>

#include "host_state.hpp"
#include "nbt/frontend/hints.hpp"
#include "nbt/ui/kit_text.hpp"

namespace nbt {
namespace retro {

namespace {

const char* kit(ui::kit::TextId id) {
  return ui::kit::word(id);
}

const char* system_name(const Host& h) {
  return h.config.system ? h.config.system : word(R_GAMES);
}

/* A core with several discs (and the calls to change them): the pause menu
 * gets a disc row after the slot. */
bool has_discs(const Host& h) {
  return h.disk.get_num_images && h.disk.get_image_index && h.disk.set_image_index &&
         h.disk.set_eject_state && h.disk.get_num_images() > 1;
}

void fill_pause_items(Host& h) {
  char text[ui::kTextMax + 1], slot[12], a[12], b[12];
  ui::ItemList<8>& items = h.pause_items;
  items.clear();
  items.add(kit(ui::kit::K_RESUME));
  snprintf(slot, sizeof(slot), "%u", h.slot);
  ui::textf(text, sizeof(text), word(R_SAVE_STATE), slot);
  items.add(text);
  ui::textf(text, sizeof(text), word(R_LOAD_STATE), slot);
  items.add(text);
  ui::textf(text, sizeof(text), word(R_SLOT), slot);
  items.add(text);
  h.menu_disc = has_discs(h);
  if (h.menu_disc) {
    const unsigned count = h.disk.get_num_images(), index = h.disk.get_image_index();
    snprintf(a, sizeof(a), "%u", index + 1);
    snprintf(b, sizeof(b), "%u", count);
    if (index < count) {
      ui::textf(text, sizeof(text), word(R_DISC), a, b);
    } else {
      ui::textf(text, sizeof(text), word(R_DISC_NONE), b);
    }
    items.add(text);
  }
  items.add(word(R_RESET));
  items.add(word(R_OTHER_GAME));
  items.add(kit(ui::kit::K_QUIT), ui::kItemAction);
}

/* The bottom line: how to choose with the input in use. */
const char* hint(Host& h) {
  const int family = h.mapper.pad_family();
  if (family < 0) return kit(ui::kit::K_CHOOSE_HINT);
  ui::textf(h.lines[1], sizeof(h.lines[1]), word(R_CHOOSE_WITH), frontend::confirm_name(family),
            frontend::cancel_name(family));
  return h.lines[1];
}

/* The frames shown each second, and what one costs the core: near a frame's
 * time (16.7 ms at 60 fps), it has nothing to spare. */
const char* fps_badge(Host& h) {
  char fps[12];
  snprintf(fps, sizeof(fps), "%u", h.fps);
  ui::textf(h.fps_text, sizeof(h.fps_text), kit(ui::kit::K_FPS), fps);
  const size_t n = strlen(h.fps_text);
  snprintf(h.fps_text + n, sizeof(h.fps_text) - n, " %u.%u ms", h.core_us_average / 1000u,
           h.core_us_average % 1000u / 100u);
  return h.fps_text;
}

/* The game's last frame with `page` over it, shown. On a window shown by
 * the CPU (the original NBT) the frame is placed as FrameVideo would draw it
 * and the window puts them together. */
void show_frame(Host& h, ui::Page& page, uint64_t now) {
  app::VideoEgl& video = h.window.video();
#if NBT_VIDEO_CPU_FRAMES
  if (video.cpu_only()) {
    ui::Picture p = ui::picture(NULL, 0, 0, 0);
    int w = 0, height = 0;
    if (h.frame.cpu_frame(&p.pixels, &w, &height, &p.pitch, &p.layout)) {
      p.width = w;
      p.height = height;
      frontend::FrameVideo::place(h.window.width(), h.window.height(), w, height, h.frame_options,
                                  &p.x, &p.y, &p.w, &p.h);
      p.rotation = h.frame_options.rotation;
    }
    h.window.present_over(p, page, now);
    return;
  }
#endif
  h.frame.draw(video.window_width(), video.window_height(), h.frame_options);
  h.window.draw_over(page, now);
  video.swap();
}

}  // namespace

size_t GameItems::count() const {
  return h_.list_count + 1;
}

void GameItems::get(size_t index, ui::Item& item) const {
  memset(&item, 0, sizeof(item));
  if (index < h_.list_count) {
    item.text = h_.list_labels[index];
  } else {  // after the games: up from the first one reaches it
    item.text = kit(ui::kit::K_QUIT);
    item.style = ui::kItemAction;
  }
}

void fill_page(Host& h, uint64_t now) {
  ui::Page& p = h.page;
  p = ui::Page();
  p.toast = h.notice[0] && now < h.notice_until_ms ? h.notice : NULL;
  if (h.menu_kind == kMenuPause) {
    fill_pause_items(h);
    p.title = h.title;
    p.items = &h.pause_items;
    p.backdrop = ui::kBackdropDim;
    p.hint = hint(h);
  } else if (h.menu_kind == kMenuGames || !h.loaded) {
    p.title = system_name(h);
    p.items = &h.game_items;
    if (h.list_count) {
      char count[12];
      snprintf(count, sizeof(count), "%u", static_cast<unsigned>(h.list_count));
      ui::textf(h.lines[0], sizeof(h.lines[0]), word(R_GAMES_COUNT), count);
      p.status = h.lines[0];
      p.add_line(word(R_CHOOSE_GAME));
    } else {
      p.add_line(word(R_NO_GAMES));
      p.add_line(word(R_NO_GAMES_USB));
    }
    p.hint = hint(h);
  } else {  // the game: only what floats over it
    p.backdrop = ui::kBackdropNone;
    if (h.show_fps) p.badge = fps_badge(h);
    return;
  }
  const size_t n = p.item_count();
  if (h.focus >= n) h.focus = n ? n - 1 : 0;
  p.focus = h.focus;
}

void present(Host& h, uint64_t now) {
  fill_page(h, now);
  show_frame(h, h.page, now);
  h.screen_dirty = false;
  h.drawn_ms = now;
  const unsigned due = h.window.renderer().due_ms(now);
  h.motion_due_ms = due ? now + due : 0;
}

void draw_loading(Host& h, uint64_t now) {
  ui::Page& p = h.page;
  p = ui::Page();
  p.title = system_name(h);
  ui::textf(h.lines[0], sizeof(h.lines[0]), kit(ui::kit::K_LOADING_NAME), h.title);
  p.add_line(h.lines[0]);
  if (h.load_fraction >= 0.0f) p.progress = static_cast<int>(h.load_fraction * 100.0f + 0.5f);
  show_frame(h, p, now);
  h.load_drawn_ms = now;
  ++h.load_draws;
  h.screen_dirty = true; /* whatever comes next draws over it */
}

}  // namespace retro
}  // namespace nbt
