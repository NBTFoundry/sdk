// SPDX-License-Identifier: MPL-2.0
/* What a page does by itself (nbt/ui/motion.hpp): animate() works out, from
 * the page and the time, how far each moving part is; render() draws them
 * there and redraws only their parts (ui/redraw.cpp). A page drawn without
 * animate() shows everything arrived. */
#include "nbt/ui/motion.hpp"

#include <string.h>

#include "nbt/ui/art.hpp"
#include "nbt/ui/draw.hpp"
#include "page_state.hpp"

namespace nbt {
namespace ui {
namespace {

const uint64_t kCursorMs = 140, kRiseMs = 160, kBarMs = 260, kToastInMs = 160, kToastOutMs = 220;
const uint64_t kDotMs = 400, kNameStepMs = 60;
const unsigned kFrameMs = 16, kNameMs = 60;

bool enabled = true;

/* 0..256 of the way after `elapsed` of `duration`: fast, then settling. */
int32_t ease(uint64_t elapsed, uint64_t duration) {
  if (elapsed >= duration) return 256;
  const int32_t left = 256 - static_cast<int32_t>(elapsed * 256u / duration);
  return 256 - left * left / 256 * left / 256;
}

uint64_t since(uint64_t now, uint64_t then) {
  return now > then ? now - then : 0;
}

int32_t mix(int32_t from, int32_t to, int32_t at) {
  return from + (to - from) * at / 256;
}

/* A bar's value: there at once when new or going back, else on its way. */
void glide(page::Glide& g, int target, bool fresh, uint64_t now) {
  if (target < 0) {
    g.set = false;
    return;
  }
  const int32_t to = (target > 100 ? 100 : target) * 10;
  if (!g.set || fresh || to < g.at) {
    g.set = true;
    g.from = g.to = g.at = to;
    g.start = now;
    return;
  }
  if (to != g.to) {
    g.from = g.at;
    g.to = to;
    g.start = now;
  }
  g.at = mix(g.from, g.to, ease(since(now, g.start), kBarMs));
}

bool gliding(const page::Glide& g) {
  return g.set && g.at != g.to;
}

/* A grid's focused tile with a name too long for it: the name scrolls to
 * and fro. */
void scroll_name(PageRenderer::State& s, Page& p, uint64_t now) {
  if (p.list != kListGrid || p.focus >= p.item_count() || p.dialog) {
    s.focus_name = 0;
    p.name_tick = 0;
    return;
  }
  Item item = Item();
  p.items->get(p.focus, item);
  const uint32_t name = page::hash_value(page::hash_text(page::kSeed, item.text), p.focus);
  if (name != s.focus_name) {
    s.focus_name = name;
    s.focus_ms = now;
    p.name_tick = 0;
  } else if (s.name_overflows && now >= s.focus_ms) {
    const unsigned step = static_cast<unsigned>(((now - s.focus_ms) / kNameStepMs) % 100);
    p.name_tick = step <= 14 || step >= 95 ? 0
                  : step <= 54             ? step - 14
                  : step <= 74             ? 40
                                           : (95 - step) * 40 / 21;
  }
}

void notice(page::Motion& m, const char* text, uint64_t now) {
  if (text && text[0]) {
    if (m.toast_leaving || strncmp(m.toast, text, kTextMax)) {
      const bool again = m.toast_leaving && !strncmp(m.toast, text, kTextMax);
      utf8_copy(m.toast, sizeof(m.toast), text);
      m.toast_leaving = false;
      if (!again) m.toast_ms = now;  // another text: it comes anew
    }
    m.toast_at = ease(since(now, m.toast_ms), kToastInMs);
  } else if (m.toast[0]) {
    if (!m.toast_leaving) {
      m.toast_leaving = true;
      m.toast_ms = now;
    }
    const uint64_t gone = since(now, m.toast_ms);
    m.toast_at = gone >= kToastOutMs ? 0 : 256 - static_cast<int32_t>(gone * 256u / kToastOutMs);
    if (!m.toast_at) m.toast[0] = 0;
  } else {
    m.toast_at = 0;
  }
}

}  // namespace

void set_motion(bool on) {
  enabled = on;
}

bool motion() {
  return enabled;
}

void PageRenderer::animate(Page& p, uint64_t now) {
  State& s = *s_;
  scroll_name(s, p, now);
  page::Motion& m = s.m;
  if (!enabled) {
    m = page::Motion();
    return;
  }
  uint32_t id = page::hash_text(page::kSeed, p.title);
  id = page::hash_value(id, p.list);
  id = page::hash_value(id, p.item_count());
  const bool same = m.seen && m.page == id;
  if (!same) {
    m.cursor_moving = false;
  } else if (p.focus != m.focus) {  // from where it is now, also on its way
    m.cursor_moving = true;
    m.cursor_ms = now;
    m.from = s.cursor_drawn;
    m.from_space = s.cursor_space;
    m.from_set = s.cursor_valid;
  }
  m.cursor = m.cursor_moving ? ease(since(now, m.cursor_ms), kCursorMs) : 256;
  if (m.cursor >= 256) m.cursor_moving = false;
  glide(m.progress, p.progress, !same, now);
  glide(m.step, p.step_label ? p.step_progress : -1, !same, now);
  glide(m.dialog_progress, p.dialog ? p.dialog->progress : -1, !m.dialog, now);
  if (p.dialog && !m.dialog) {  // over a page already shown: it rises into place
    m.dialog_ms = now;
    m.rising = m.seen;
  }
  m.dialog = p.dialog != NULL;
  m.rise = m.dialog && m.rising ? ease(since(now, m.dialog_ms), kRiseMs) : 256;
  if (m.rise >= 256) m.rising = false;
  notice(m, p.toast, now);
  m.dots = p.busy ? 1 + static_cast<unsigned>(now / kDotMs % 3) : 0;
  const Art* art = page::art_of(p);
  if (art != m.art || (!same && art && !art->loop)) {  // another one, or once more on another page
    m.art = art;
    m.art_ms = now;
  }
  m.art_frame = art ? draw::art_frame(*art, since(now, m.art_ms)) : 0;
  m.page = id;
  m.focus = p.focus;
  m.seen = true;
  m.live = true;
}

unsigned PageRenderer::due_ms(uint64_t now) const {
  const State& s = *s_;
  const page::Motion& m = s.m;
  if (m.seen &&
      (m.cursor_moving || m.rising || gliding(m.progress) || gliding(m.step) ||
       gliding(m.dialog_progress) || (m.toast[0] && (m.toast_leaving || m.toast_at < 256)))) {
    return kFrameMs;
  }
  unsigned due = 0;
  if (m.seen && m.dots) due = static_cast<unsigned>(kDotMs - now % kDotMs);
  if (s.name_overflows && s.focus_name != 0) due = kNameMs;
  if (m.seen && m.art && (m.art->loop || m.art_frame + 1u < m.art->frames)) {  // its next frame
    const unsigned step = draw::art_frame_ms(*m.art);
    const unsigned left = step - static_cast<unsigned>(since(now, m.art_ms) % step);
    if (!due || left < due) due = left;
  }
  return due;
}

bool PageRenderer::animating() const {
  return due_ms(0) != 0;
}

uint32_t PageRenderer::motion_key() const {
  const page::Motion& m = s_->m;
  const int32_t values[] = {m.cursor,
                            m.rise,
                            m.progress.at,
                            m.step.at,
                            m.dialog_progress.at,
                            m.toast_at,
                            static_cast<int32_t>(m.dots),
                            static_cast<int32_t>(m.art_frame)};
  return page::hash_text(page::hash_value(page::kSeed, values), m.toast);
}

namespace page {

int32_t cursor_at(const PageRenderer::State& s) {
  return s.moving ? s.m.cursor : 256;
}

int32_t rise_at(const PageRenderer::State& s) {
  return s.moving ? s.m.rise : 256;
}

int32_t permille(const PageRenderer::State& s, const Glide& g, int progress) {
  if (s.moving && g.set) return g.at;
  return (progress < 0 ? 0 : progress > 100 ? 100 : progress) * 10;
}

const char* toast_text(const PageRenderer::State& s) {
  const char* text = s.moving ? s.m.toast : s.p->toast;
  return text && text[0] ? text : NULL;
}

int32_t toast_at(const PageRenderer::State& s) {
  return s.moving ? s.m.toast_at : 256;
}

unsigned busy_dots(const PageRenderer::State& s) {
  return !s.p->busy ? 0 : s.moving && s.m.dots ? s.m.dots : 3;
}

const Art* art_of(const Page& p) {
  if (p.spinner) return p.art ? p.art : &art::kLoading;
  if (!p.art || p.custom) return NULL;
  return p.item_count() && p.list != kListRows ? NULL : p.art;  // a grid's tiles take the page
}

unsigned art_frame(const PageRenderer::State& s, const Art& art) {
  return s.moving && s.m.art == &art ? s.m.art_frame : art.rest;
}

uint32_t motion_key(const PageRenderer::State& s) {
  const int32_t values[] = {
      cursor_at(s),
      rise_at(s),
      permille(s, s.m.progress, s.p->progress),
      permille(s, s.m.step, s.p->step_progress),
      permille(s, s.m.dialog_progress, s.p->dialog ? s.p->dialog->progress : 0),
      toast_at(s),
      static_cast<int32_t>(busy_dots(s)),
      static_cast<int32_t>(s.moving && s.m.from_set),
      static_cast<int32_t>(s.moving ? s.m.art_frame : 0)};
  uint32_t h = hash_text(hash_value(kSeed, values), toast_text(s));
  if (s.moving && s.m.cursor < 256) h = hash_value(hash_value(h, s.m.from), s.m.from_space);
  return h;
}

lv_area_t cursor_place(PageRenderer::State& s, uint32_t space, const lv_area_t& to, int32_t reach,
                       lv_opa_t* opa) {
  const int32_t at = cursor_at(s);
  lv_area_t place = to;
  *opa = LV_OPA_COVER;
  if (at < 256) {
    const lv_area_t& from = s.m.from;
    const int32_t dx = from.x1 - to.x1, dy = from.y1 - to.y1;
    const bool near = s.m.from_set && s.m.from_space == space && (dx == 0 || dy == 0) &&
                      dx <= reach && -dx <= reach && dy <= reach && -dy <= reach;
    if (near) {
      place.x1 = mix(from.x1, to.x1, at);
      place.y1 = mix(from.y1, to.y1, at);
      place.x2 = place.x1 + (to.x2 - to.x1);
      place.y2 = place.y1 + (to.y2 - to.y1);
    } else {  // too far to slide, or from nowhere: it appears
      *opa = static_cast<lv_opa_t>(at * 255 / 256);
    }
  }
  s.cursor_drawn = place;
  s.cursor_space = space;
  s.cursor_valid = true;
  return place;
}

void cursor_gone(PageRenderer::State& s) {
  s.cursor_valid = false;
}

}  // namespace page
}  // namespace ui
}  // namespace nbt
