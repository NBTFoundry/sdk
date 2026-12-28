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
const uint64_t kDotMs = 400, kNameStepMs = 60, kEnterMs = 170, kDrainMs = 1000;
const unsigned kFrameMs = 16, kNameMs = 60, kDrainFrameMs = 50, kHoldFrameMs = 33;
/* A page on its way in draws everything under its title again each time it
 * moves: it moves every 33 ms (four steps, then at rest), not every frame,
 * and has arrived once within a pixel or two of its place
 * (tests/ui_perf.cpp has the budget). */
const unsigned kEnterFrameMs = 33;
const int32_t kEnterDone = 250;
/* A bar at work: a band of light runs along it, then it waits. */
const uint64_t kSheenRunMs = 1100, kSheenEveryMs = 2600;
const unsigned kSheenFrameMs = 33;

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

/* A countdown: there at once when new or longer again, else draining evenly
 * to what is left (told about once a second). */
void drain(page::Glide& g, int target, bool fresh, uint64_t now) {
  if (target < 0) {
    g.set = false;
    return;
  }
  const int32_t to = (target > 100 ? 100 : target) * 10;
  if (!g.set || fresh || to > g.at) {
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
  const uint64_t gone = since(now, g.start);
  g.at = gone >= kDrainMs ? g.to
                          : g.from + (g.to - g.from) * static_cast<int32_t>(gone) /
                                         static_cast<int32_t>(kDrainMs);
}

bool gliding(const page::Glide& g) {
  return g.set && g.at != g.to;
}

/* A bar shown and not full: its sheen runs. */
bool working(const page::Glide& g) {
  return g.set && g.at < 1000;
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

/* A picture begun at `start`, at `frame`: `due` is no later than its next one. */
void next_frame(const Art& art, unsigned frame, uint64_t start, uint64_t now, unsigned* due) {
  if (!art.loop && frame + 1u >= art.frames) return;  // it rests on its last
  const unsigned step = draw::art_frame_ms(art);
  const unsigned left = step - static_cast<unsigned>(since(now, start) % step);
  if (!*due || left < *due) *due = left;
}

/* The frames of a Custom's pictures: 0 where there is none. */
void played_frames(const page::Motion& m, bool moving, int32_t* out) {
  for (size_t i = 0; i < page::kPlayed; ++i) {
    out[i] = moving && m.played[i].art ? static_cast<int32_t>(m.played[i].frame) : 0;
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
  if (!same && m.seen && p.depth != m.depth && !p.qr) {  // deeper: from the right
    m.entering = true;
    m.enter_side = p.depth > m.depth ? 1 : -1;
    m.enter_ms = now;
    ++m.entries;
  } else if (!same) {
    m.entering = false;
  }
  m.depth = p.depth;
  m.enter = m.entering
                ? ease(since(now, m.enter_ms) / kEnterFrameMs * kEnterFrameMs, kEnterMs)
                : 256;
  if (m.enter >= kEnterDone) {
    m.enter = 256;
    m.entering = false;
  }
  drain(m.countdown, p.countdown, !same, now);
  if (p.hold_ms && (!m.holding || !same || p.focus != m.focus)) {
    m.holding = true;
    m.hold_ms = now;
  } else if (!p.hold_ms) {
    m.holding = false;
  }
  const uint64_t held = m.holding ? since(now, m.hold_ms) : 0;
  m.hold = !m.holding ? 0 : held >= p.hold_ms ? 256 : static_cast<int32_t>(held * 256u / p.hold_ms);
  glide(m.progress, p.progress, !same, now);
  glide(m.step, p.step_label ? p.step_progress : -1, !same, now);
  glide(m.dialog_progress, p.dialog ? p.dialog->progress : -1, !m.dialog, now);
  if (p.dialog) {  // the same dialog: its cursor slides to another answer; its picture plays
    const Dialog& d = *p.dialog;
    const uint32_t shown = page::hash_value(page::hash_text(page::kSeed, d.title), d.item_count);
    const int32_t to = static_cast<int32_t>(d.focus) * 256;
    const bool came = !m.dialog || shown != m.dialog_id;
    if (came) {
      m.answer_moving = false;
    } else if (d.focus != m.dialog_focus) {
      m.answer_from = m.answer;
      m.answer_moving = true;
      m.answer_ms = now;
    }
    const int32_t way = m.answer_moving ? ease(since(now, m.answer_ms), kCursorMs) : 256;
    if (way >= 256) m.answer_moving = false;
    m.answer = m.answer_moving ? mix(m.answer_from, to, way) : to;
    m.dialog_id = shown;
    m.dialog_focus = d.focus;
    if (came || d.art != m.dialog_art.art) {
      m.dialog_art.art = d.art;
      m.dialog_art.ms = now;
    }
    m.dialog_art.frame = d.art ? draw::art_frame(*d.art, since(now, m.dialog_art.ms)) : 0;
  } else {
    m.answer_moving = false;
    m.dialog_art = page::Playing();
  }
  bool at_work = working(m.progress) || working(m.dialog_progress);
  for (size_t i = 0; i < page::kPlayed; ++i) {
    page::LiveBar& bar = m.bars[i];
    if (!bar.set) continue;
    glide(bar.glide, bar.target, false, now);
    at_work = at_work || working(bar.glide);
  }
  m.sheen = at_work && now % kSheenEveryMs < kSheenRunMs
                ? static_cast<int32_t>(now % kSheenEveryMs * 1000u / kSheenRunMs)
                : -1;
  const uint32_t tabs = page::hash_value(page::hash_text(page::kSeed, p.title), p.header.tab_count);
  if (!m.seen || tabs != m.tabs_id || !p.header.tab_count) {
    m.tab_moving = false;
  } else if (p.header.tab != m.tab) {
    m.tab_from = m.tab;
    m.tab_moving = true;
    m.tab_ms = now;
  }
  m.tab_at = m.tab_moving ? ease(since(now, m.tab_ms), kCursorMs) : 256;
  if (m.tab_at >= 256) m.tab_moving = false;
  m.tabs_id = tabs;
  m.tab = p.header.tab;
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
  m.now = now;
  for (size_t i = 0; i < page::kPlayed; ++i) {
    page::Playing& playing = m.played[i];
    if (!playing.art) continue;
    if (!same && !playing.art->loop) {  // once more on another page
      playing.art = NULL;
      playing.frame = 0;
    } else {
      playing.frame = draw::art_frame(*playing.art, since(now, playing.ms));
    }
  }
  m.page = id;
  m.focus = p.focus;
  m.seen = true;
  m.live = true;
}

unsigned PageRenderer::due_ms(uint64_t now) const {
  const State& s = *s_;
  const page::Motion& m = s.m;
  if (m.seen &&
      (m.cursor_moving || m.rising || m.answer_moving || m.tab_moving ||
       gliding(m.progress) ||
       gliding(m.step) ||
       gliding(m.dialog_progress) || (m.toast[0] && (m.toast_leaving || m.toast_at < 256)))) {
    return kFrameMs;
  }
  unsigned due = 0;
  if (m.seen && m.holding && m.hold < 256) return kHoldFrameMs;
  if (m.seen && m.entering) {  // its next step
    due = kEnterFrameMs - static_cast<unsigned>(since(now, m.enter_ms) % kEnterFrameMs);
  }
  if (m.seen && gliding(m.countdown) && (!due || kDrainFrameMs < due)) due = kDrainFrameMs;
  if (m.seen && m.dots) {
    const unsigned left = static_cast<unsigned>(kDotMs - now % kDotMs);
    if (!due || left < due) due = left;
  }
  if (s.name_overflows && s.focus_name != 0 && (!due || kNameMs < due)) due = kNameMs;
  if (m.seen && m.art) next_frame(*m.art, m.art_frame, m.art_ms, now, &due);
  for (size_t i = 0; m.seen && i < page::kPlayed; ++i) {
    const page::Playing& playing = m.played[i];
    if (playing.art) next_frame(*playing.art, playing.frame, playing.ms, now, &due);
  }
  if (m.seen && m.dialog_art.art) {
    next_frame(*m.dialog_art.art, m.dialog_art.frame, m.dialog_art.ms, now, &due);
  }
  bool at_work = m.seen && (working(m.progress) || working(m.dialog_progress));
  for (size_t i = 0; m.seen && i < page::kPlayed; ++i) {
    const page::LiveBar& bar = m.bars[i];
    if (!bar.set) continue;
    if (gliding(bar.glide) || bar.target * 10 != bar.glide.to) return kFrameMs;
    at_work = at_work || working(bar.glide);
  }
  if (at_work) {  // the sheen's next step, or its next run
    const uint64_t t = now % kSheenEveryMs;
    const unsigned left = t < kSheenRunMs ? kSheenFrameMs : static_cast<unsigned>(kSheenEveryMs - t);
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
                            static_cast<int32_t>(m.art_frame),
                            m.dialog ? m.answer : 0,
                            m.tab_at,
                            static_cast<int32_t>(m.dialog_art.art ? m.dialog_art.frame : 0),
                            m.sheen,
                            m.entering ? m.enter : 256,
                            m.countdown.set ? m.countdown.at : -1,
                            m.hold};
  int32_t played[page::kPlayed], bars[page::kPlayed];
  played_frames(m, true, played);
  for (size_t i = 0; i < page::kPlayed; ++i) bars[i] = m.bars[i].set ? m.bars[i].glide.at : -1;
  uint32_t h = page::hash_value(page::hash_value(page::kSeed, values), played);
  return page::hash_text(page::hash_value(h, bars), m.toast);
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

int32_t answer_at(const PageRenderer::State& s) {
  if (!s.p->dialog) return 0;
  return s.moving && s.m.dialog ? s.m.answer : static_cast<int32_t>(s.p->dialog->focus) * 256;
}

unsigned dialog_art_frame(const PageRenderer::State& s, const Art& art) {
  return s.moving && s.m.dialog_art.art == &art ? s.m.dialog_art.frame : art.rest;
}

int32_t tab_slide(const PageRenderer::State& s, size_t* from) {
  *from = s.m.tab_from;
  return s.moving && s.m.tab_moving ? s.m.tab_at : 256;
}

const Art* art_of(const Page& p) {
  if (p.spinner) return p.art ? p.art : &art::kLoading;
  if (!p.art || p.custom) return NULL;
  return p.item_count() && p.list != kListRows ? NULL : p.art;  // a grid's tiles take the page
}

unsigned art_frame(const PageRenderer::State& s, const Art& art) {
  return s.moving && s.m.art == &art ? s.m.art_frame : art.rest;
}

void played_end(PageRenderer::State& s) {
  for (size_t i = s.played_count; i < kPlayed; ++i) s.m.played[i] = Playing();
  for (size_t i = s.bar_count; i < kPlayed; ++i) s.m.bars[i] = LiveBar();
}

int32_t enter_at(const PageRenderer::State& s, int* side) {
  *side = s.m.enter_side;
  return s.moving && s.m.entering ? s.m.enter : 256;
}

int32_t countdown_at(const PageRenderer::State& s) {
  if (s.moving && s.m.countdown.set) return s.m.countdown.at;
  const int left = s.p->countdown;
  return (left < 0 ? 0 : left > 100 ? 100 : left) * 10;
}

int32_t hold_at(const PageRenderer::State& s) {
  if (!s.p->hold_ms) return 0;
  return s.moving && s.m.holding ? s.m.hold : 256;
}

int32_t sheen_at(const PageRenderer::State& s, int32_t permille) {
  return s.moving && permille < 1000 ? s.m.sheen : -1;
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
      static_cast<int32_t>(s.moving ? s.m.art_frame : 0),
      s.p->dialog ? answer_at(s) : 0,
      s.moving ? s.m.tab_at : 256,
      static_cast<int32_t>(s.moving && s.m.dialog_art.art ? s.m.dialog_art.frame : 0),
      s.moving ? s.m.sheen : -1,
      s.moving && s.m.entering ? s.m.enter : 256,
      s.p->countdown >= 0 ? countdown_at(s) : -1,
      hold_at(s)};
  int32_t played[kPlayed], bars[kPlayed];
  played_frames(s.m, s.moving, played);
  for (size_t i = 0; i < kPlayed; ++i) bars[i] = s.moving && s.m.bars[i].set ? s.m.bars[i].glide.at : -1;
  uint32_t h = hash_value(hash_value(hash_value(kSeed, values), played), bars);
  h = hash_text(h, toast_text(s));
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

int draw::play(const DrawContext& where, const Art& art, int32_t x, int32_t y) {
  PageRenderer::State* s = static_cast<PageRenderer::State*>(where.kit);
  unsigned frame = art.rest;
  if (s && s->played_count < page::kPlayed) {
    const size_t i = s->played_count++;
    page::Playing& playing = s->m.played[i];
    if (s->moving) {
      if (playing.art != &art) {  // another one here: from its start
        playing.art = &art;
        playing.ms = s->m.now;
        playing.frame = 0;
      }
      frame = playing.frame;
    }
    page::Region& part = s->next.played[i];
    part.area = page::area(x, y, px(art.size), px(art.size));
    part.key = page::hash_value(page::hash_value(page::kSeed, &art), frame);
  }
  return picture(where.colors, where.screen, x, y, art, frame);
}

int draw::live_bar(const DrawContext& where, int32_t x, int32_t y, int32_t width, int progress,
                   int parts) {
  PageRenderer::State* s = static_cast<PageRenderer::State*>(where.kit);
  progress = progress < 0 ? 0 : progress > 100 ? 100 : progress;
  int32_t at = progress * 10, sheen = -1;
  if (s && s->bar_count < page::kPlayed) {
    const size_t i = s->bar_count++;
    page::LiveBar& bar = s->m.bars[i];
    if (s->moving) {
      if (!bar.set) {  // new here: where it is, at once
        bar.set = true;
        bar.glide.set = false;
        glide(bar.glide, progress, true, s->m.now);
      }
      bar.target = progress;
      at = bar.glide.at;
      sheen = page::sheen_at(*s, at);
    }
    page::Region& part = s->next.live[i];
    part.area = page::area(x, y, width, px(kBarHeight));
    part.key = page::hash_value(page::hash_value(page::kSeed, at), sheen);
  }
  return progress_bar(where.colors, where.screen, x, y, width, at, sheen, parts);
}

lv_area_t draw::slide_cursor(const DrawContext& where, uint32_t space, const lv_area_t& to,
                             lv_opa_t* opa) {
  PageRenderer::State* s = static_cast<PageRenderer::State*>(where.kit);
  if (!s) {
    if (opa) *opa = LV_OPA_COVER;
    return to;
  }
  const int32_t w = to.x2 - to.x1 + 1, h = to.y2 - to.y1 + 1;
  const int32_t reach = (w > h ? w : h) * 3;
  lv_opa_t local = LV_OPA_COVER;
  const lv_area_t at = page::cursor_place(*s, space, to, reach, &local);
  if (opa) *opa = local;
  s->next.cursor.area = at;
  s->next.cursor.key =
      page::hash_value(page::hash_value(page::hash_value(page::kSeed, at.x1), at.y1), local);
  return at;
}

int draw::countdown_bar(const DrawContext& where, int32_t x, int32_t y, int32_t width,
                        int countdown, uint32_t color) {
  PageRenderer::State* s = static_cast<PageRenderer::State*>(where.kit);
  const Palette& c = where.colors;
  const int32_t h = px(3);
  const int32_t permille = s ? page::countdown_at(*s)
                             : (countdown < 0 ? 0 : countdown > 100 ? 100 : countdown) * 10;
  const int32_t left = width * permille / 1000;
  const uint32_t fill = color ? color : c.accent;
  if (!box(where.screen, x, y, width, h, c.track, LV_OPA_COVER, corner(c, h)) ||
      (left >= h && !box(where.screen, x, y, left, h, fill, LV_OPA_COVER, corner(c, h)))) {
    return -1;
  }
  if (s) {
    s->next.countdown.area = page::area(x, y, width, h);
    s->next.countdown.key = page::hash_value(page::kSeed, permille);
  }
  return 0;
}

}  // namespace ui
}  // namespace nbt
