// SPDX-License-Identifier: MPL-2.0
// The SDK's bridge unit tests: companion, diag, SOME/IP, DSI and bridge 1.6.
#include "sdk_test.hpp"

namespace {

// Capability companion (bridge 1.9): the page on fd 11, written when it
// changes, and the phone's events read in order.
void test_companion() {
  using nbt::app::Companion;
  char dir[] = "/tmp/nbt-sdk-companion-XXXXXX", page_path[96], events_path[96], text[4097];
  CHECK(mkdtemp(dir) != NULL);
  snprintf(page_path, sizeof(page_path), "%s/page", dir);
  snprintf(events_path, sizeof(events_path), "%s/events", dir);
  unsetenv("NBT_COMPANION_FD");
  {
    Companion none;
    CHECK(!none.init() && !none.available() && !none.publish());
  }
  const int page = open(page_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(page >= 0 && dup2(page, 11) == 11 && close(page) == 0);
  setenv("NBT_COMPANION_FD", "11", 1);
  setenv("NBT_COMPANION_EVENTS", events_path, 1);
  Companion c;
  CHECK(c.init() && c.available());
  const char* const modes[] = {"eco", "sport"};
  c.begin();
  CHECK(c.title("Boost") && c.text("1.2 bar") && c.button("go", "Go"));
  CHECK(c.toggle("log", "Log", true) && c.choice("mode", "Mode", "sport", modes, 2));
  CHECK(c.progress("Oil", 75) && c.search("Search the web", "BMW P0171"));
  CHECK(!c.title("") && !c.text("a\tb") && !c.button("Go", "Go") && !c.progress("Oil", 101));
  CHECK(!c.search("", "P0171") && !c.search("Search", "a\tb") && !c.search("Search", NULL));
  CHECK(!c.choice("mode", "Mode", "race", modes, 2) && !c.choice("mode", "Mode", "eco", modes, 0));
  CHECK(c.publish());
  const char expected[] =
      "1\ntitle\tBoost\ntext\t1.2 bar\nbutton\tgo\tGo\ntoggle\tlog\tLog\t1\n"
      "choice\tmode\tMode\tsport\teco,sport\nprogress\tOil\t75\n"
      "search\tSearch the web\tBMW P0171\n";
  memset(text, 0, sizeof(text));
  CHECK(pread(11, text, sizeof(text) - 1, 0) == static_cast<ssize_t>(strlen(expected)) &&
        !strcmp(text, expected));
  uint64_t sequence = 0;
  CHECK(!nbt_companion_page_check(text, strlen(text), &sequence) && sequence == 1);
  c.begin();
  CHECK(c.title("Boost") && c.text("1.2 bar") && c.button("go", "Go"));
  CHECK(c.toggle("log", "Log", true) && c.choice("mode", "Mode", "sport", modes, 2));
  CHECK(c.progress("Oil", 75) && c.search("Search the web", "BMW P0171") && c.publish());
  CHECK(pread(11, text, 2, 0) == 2 && !memcmp(text, "1\n", 2)); /* unchanged, not rewritten */
  c.begin();
  CHECK(c.title("Done") && c.publish());
  memset(text, 0, sizeof(text));
  CHECK(pread(11, text, sizeof(text) - 1, 0) == 13 && !strcmp(text, "2\ntitle\tDone\n"));
  c.begin();
  for (unsigned i = 0; i < NBT_COMPANION_WIDGETS_MAX; ++i) CHECK(c.text("x"));
  CHECK(!c.text("x")); /* 33 */
  Companion::Event event;
  CHECK(!c.next(&event));
  const int events = open(events_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  const char lines[] = "1\tgo\t\n2\tmode\teco\nbad\n3\tlog\t0\n";
  CHECK(events >= 0 && write(events, lines, strlen(lines)) == static_cast<ssize_t>(strlen(lines)) &&
        close(events) == 0);
  CHECK(c.next(&event) && !strcmp(event.id, "go") && !event.value[0]);
  CHECK(c.next(&event) && !strcmp(event.id, "mode") && !strcmp(event.value, "eco"));
  CHECK(c.next(&event) && !strcmp(event.id, "log") && !strcmp(event.value, "0"));
  CHECK(!c.next(&event));
  // A list (bridge 1.11): one line, as many rows as fit; window requests.
  const Companion::Row rows[] = {{"0", "Alpha"}, {"1", "Beta"}, {"2", "Gamma"}};
  c.begin();
  CHECK(c.list("games", "Games", 12, 9, rows, 3) == 3 && c.publish());
  memset(text, 0, sizeof(text));
  CHECK(pread(11, text, sizeof(text) - 1, 0) > 0 &&
        !strcmp(text, "3\nlist\tgames\tGames\t12\t9\t0\tAlpha\t1\tBeta\t2\tGamma\n"));
  CHECK(!nbt_companion_page_check(text, strlen(text), &sequence) && sequence == 3);
  c.begin();
  CHECK(c.list("games", "Games", 0, 0, NULL, 0) == 0);  /* empty */
  CHECK(c.list("games", "Games", 2, 0, rows, 3) == -1); /* more rows than the total */
  CHECK(c.list("games", "Games", 3, 4, rows, 0) == -1); /* first past the end */
  const Companion::Row at[] = {{"@1", "x"}}, tab[] = {{"k", "a\tb"}};
  CHECK(c.list("games", "Games", 1, 0, at, 1) == -1 &&
        c.list("games", "Games", 1, 0, tab, 1) == -1);
  static char names[200][100];
  static Companion::Row many[200];
  for (unsigned i = 0; i < 200; ++i) {
    snprintf(names[i], sizeof(names[i]), "%u %090u", i, i);
    char* key = names[i] + 95;
    snprintf(key, 5, "%u", i);
    many[i].key = key;
    many[i].text = names[i];
  }
  c.begin();
  const int fit = c.list("games", "Games", 200, 0, many, 200);
  CHECK(fit > 20 && fit < 50); /* about 100 bytes a row in 4 KiB */
  CHECK(c.text("after") && c.publish());
  c.begin();
  CHECK(c.list("games", "Games", 200, 0, rows, 3) == 3); /* at most NBT_COMPANION_ROWS_MAX */
  unsigned first = 0;
  Companion::Event ask;
  snprintf(ask.id, sizeof(ask.id), "games");
  snprintf(ask.value, sizeof(ask.value), "@40");
  CHECK(Companion::window(ask, &first) && first == 40);
  const char* const not_windows[] = {"40", "@", "@04", "@4x", "@99999999999", ""};
  for (size_t i = 0; i < sizeof(not_windows) / sizeof(not_windows[0]); ++i) {
    snprintf(ask.value, sizeof(ask.value), "%s", not_windows[i]);
    CHECK(!Companion::window(ask, &first));
  }
  CHECK(!nbt_companion_window_parse("@0", 2, &first) && first == 0);
  close(11);
  unlink(page_path);
  unlink(events_path);
  rmdir(dir);
  unsetenv("NBT_COMPANION_FD");
  unsetenv("NBT_COMPANION_EVENTS");
  g_tests_run++;
}

/* Bridge 1.6: the hold request and answer, the network rules, car data. */
// Capability diag (bridge 1.8): requests out, answers matched by id, the
// helpers unwrap positive and negative answers.
struct DiagCancelCtx {
  int peer_fd;
  nbt::app::Diag* diag;
};

static void* cancel_diag_after_request(void* arg) {
  DiagCancelCtx* ctx = static_cast<DiagCancelCtx*>(arg);
  struct pollfd p = {ctx->peer_fd, POLLIN, 0};
  if (poll(&p, 1, 2000) == 1) {
    uint8_t buf[64];
    (void)recv(ctx->peer_fd, buf, sizeof(buf), 0);
  }
  ctx->diag->cancel();
  return NULL;
}

void test_diag() {
  using nbt::app::Diag;
  int pair[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  CHECK(dup2(pair[0], 10) == 10);
  setenv("NBT_DIAG_FD", "10", 1);
  Diag diag;
  CHECK(diag.init() && diag.available());
  // A stale answer (another id) is skipped; id 1 answers the first request.
  uint8_t wire[64];
  const uint8_t stale[] = {0x62, 0x00, 0x00};
  int n = nbt_diag_reply_encode(0x12, 99, NBT_DIAG_OK, NBT_DIAG_VIA_HSFZ, stale, 3, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  const uint8_t value[] = {0x62, 0xf4, 0x0c, 0x1a, 0xf8};
  n = nbt_diag_reply_encode(0x12, 1, NBT_DIAG_OK, NBT_DIAG_VIA_HSFZ, value, 5, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  uint8_t out[16], nrc = 0;
  size_t size = 0;
  CHECK(diag.read(0x12, 0xf40c, out, sizeof(out), &size, &nrc) == Diag::kOk);
  CHECK(size == 2 && out[0] == 0x1a && out[1] == 0xf8 && nrc == 0);
  CHECK(diag.last_via() == Diag::kViaGateway);
  ssize_t got = recv(pair[1], wire, sizeof(wire), MSG_DONTWAIT);
  nbt_diag_request request;
  CHECK(got == 9 && !nbt_diag_request_decode(wire, static_cast<size_t>(got), &request));
  CHECK(request.ecu == 0x12 && request.id == 1 && request.size == 3 && request.uds[0] == 0x22);
  // A negative answer: kOk with its code.
  const uint8_t negative[] = {0x7f, 0x14, 0x22};
  n = nbt_diag_reply_encode(0x12, 2, NBT_DIAG_OK, NBT_DIAG_VIA_HSFZ, negative, 3, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  CHECK(diag.clear(0x12, &nrc) == Diag::kOk && nrc == 0x22);
  CHECK(recv(pair[1], wire, sizeof(wire), MSG_DONTWAIT) == 10);
  // A refusal comes back as such.
  n = nbt_diag_reply_encode(0x40, 3, NBT_DIAG_REFUSED, NBT_DIAG_VIA_NONE, NULL, 0, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  CHECK(diag.codes(0x40, 0xff, out, sizeof(out), &size) == Diag::kRefused && size == 0);
  CHECK(diag.last_via() == Diag::kViaNone);
  // A unit the MOST tunnel does not reach: no route, by that path.
  n = nbt_diag_reply_encode(0x19, 4, NBT_DIAG_NO_ROUTE, NBT_DIAG_VIA_MOST, NULL, 0, wire, 64);
  CHECK(send(pair[1], wire, static_cast<size_t>(n), 0) == n);
  CHECK(diag.read(0x19, 0xf150, out, sizeof(out), &size) == Diag::kNoRoute);
  CHECK(diag.last_via() == Diag::kViaMost);
  /* cancel() aborts a waiting request promptly and rejects further ones. */
  while (recv(pair[1], wire, sizeof(wire), MSG_DONTWAIT) > 0) {
  }
  DiagCancelCtx ctx = {pair[1], &diag};
  pthread_t th;
  CHECK(pthread_create(&th, NULL, cancel_diag_after_request, &ctx) == 0);
  const uint64_t t0 = monotonic_ms();
  CHECK(diag.request(0x12, value, 3, out, sizeof(out), &size, 5000) == Diag::kCancelled &&
        size == 0);
  CHECK(monotonic_ms() - t0 < 1000);
  pthread_join(th, NULL);
  CHECK(diag.request(0x12, value, 3, out, sizeof(out), &size, 5000) == Diag::kCancelled);
  CHECK(recv(pair[1], wire, sizeof(wire), MSG_DONTWAIT) < 0);
  close(10);
  close(pair[0]);
  close(pair[1]);
  unsetenv("NBT_DIAG_FD");
  Diag none;
  CHECK(!none.init() && none.request(0x12, value, 3, out, 16, &size) == Diag::kNoChannel);
  ++g_tests_run;
}

// A manager's side of `someip`: "kombi" opens and echoes each request as a
// response, "down" is unreachable, "slow" never answers, anything else is
// not in the policy. Every datagram is recorded.
struct FakeSomeipHost {
  int fd;
  volatile bool stop;
  pthread_mutex_t mutex;
  uint8_t kinds[64], links[64];
  size_t sizes[64];
  int count;
};

void* fake_someip_host(void* arg) {
  FakeSomeipHost* h = static_cast<FakeSomeipHost*>(arg);
  static uint8_t data[NBT_SOMEIP_WIRE_MAX + 1], out[NBT_SOMEIP_WIRE_MAX],
      reply[NBT_SOMEIP_MESSAGE_MAX];
  while (!h->stop) {
    struct pollfd p = {h->fd, POLLIN, 0};
    if (poll(&p, 1, 20) <= 0) continue;
    const ssize_t n = recv(h->fd, data, sizeof(data), 0);
    nbt_someip_datagram d;
    if (n <= 0 || nbt_someip_wire_decode(data, static_cast<size_t>(n), &d)) continue;
    pthread_mutex_lock(&h->mutex);
    if (h->count < 64) {
      h->kinds[h->count] = d.kind;
      h->links[h->count] = d.link;
      h->sizes[h->count++] = d.size;
    }
    pthread_mutex_unlock(&h->mutex);
    int m = -1;
    if (d.kind == NBT_SOMEIP_OPEN && d.link < 7) {
      const uint8_t refused[4] = {0, 0, 0, ECONNREFUSED};
      if (d.size == 5 && !memcmp(d.payload, "kombi", 5)) {
        m = nbt_someip_wire_encode(NBT_SOMEIP_OPENED, d.link, NBT_SOMEIP_OK, NULL, 0, out,
                                   sizeof(out));
      } else if (d.size == 4 && !memcmp(d.payload, "down", 4)) {
        m = nbt_someip_wire_encode(NBT_SOMEIP_OPENED, d.link, NBT_SOMEIP_UNREACHABLE, refused, 4,
                                   out, sizeof(out));
      } else if (!(d.size == 4 && !memcmp(d.payload, "slow", 4))) {
        m = nbt_someip_wire_encode(NBT_SOMEIP_OPENED, d.link, NBT_SOMEIP_UNDECLARED, NULL, 0, out,
                                   sizeof(out));
      }
    } else if (d.kind == NBT_SOMEIP_SEND && d.link < 7) {
      memcpy(reply, d.payload, d.size);
      reply[14] = 0x80;  // a response
      m = nbt_someip_wire_encode(NBT_SOMEIP_RECV, d.link, 0, reply, d.size, out, sizeof(out));
    }
    if (m > 0) CHECK(send(h->fd, out, static_cast<size_t>(m), 0) == m);
  }
  return NULL;
}

// Whether the host got `kind` on `link` (of `size` bytes, when not -1),
// waiting up to a second.
bool someip_host_got(FakeSomeipHost* h, uint8_t kind, uint8_t link, long size = -1) {
  for (int tries = 0; tries < 100; ++tries) {
    pthread_mutex_lock(&h->mutex);
    bool found = false;
    for (int i = 0; i < h->count && !found; ++i) {
      found = h->kinds[i] == kind && h->links[i] == link &&
              (size < 0 || h->sizes[i] == static_cast<size_t>(size));
    }
    pthread_mutex_unlock(&h->mutex);
    if (found) return true;
    usleep(10000);
  }
  return false;
}

void someip_forget(FakeSomeipHost* h) {
  pthread_mutex_lock(&h->mutex);
  h->count = 0;
  pthread_mutex_unlock(&h->mutex);
}

size_t someip_request(uint8_t* out, uint16_t method, uint8_t body) {
  const uint8_t message[] = {0xb0,
                             0x06,
                             static_cast<uint8_t>(method >> 8),
                             static_cast<uint8_t>(method),
                             0,
                             0,
                             0,
                             9,
                             0,
                             0,
                             0,
                             1,
                             1,
                             1,
                             0,
                             0,
                             body};
  memcpy(out, message, sizeof(message));
  return sizeof(message);
}

// Reads `size` bytes from a link, or fewer at its end; waits up to a second.
ssize_t someip_read(int fd, uint8_t* out, size_t size) {
  size_t got = 0;
  while (got < size) {
    struct pollfd p = {fd, POLLIN, 0};
    if (poll(&p, 1, 1000) <= 0) break;
    const ssize_t n = read(fd, out + got, size - got);
    if (n <= 0) break;
    got += static_cast<size_t>(n);
  }
  return static_cast<ssize_t>(got);
}

void test_someip() {
  using nbt::app::Someip;
  unsetenv("NBT_SOMEIP_FD");
  Someip none;
  CHECK(!none.init() && !none.available());
  CHECK(none.connect("kombi", 100) < 0 && errno == ENOTCONN);
  int pair[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  char number[16];
  snprintf(number, sizeof(number), "%d", pair[0]);
  setenv("NBT_SOMEIP_FD", number, 1);
  FakeSomeipHost host;
  memset(&host, 0, sizeof(host));
  host.fd = pair[1];
  pthread_mutex_init(&host.mutex, NULL);
  pthread_t thread;
  CHECK(pthread_create(&thread, NULL, fake_someip_host, &host) == 0);
  Someip someip;
  CHECK(someip.init() && someip.available());

  // A request written in two parts leaves as one message; the answer reads back.
  const int a = someip.connect("kombi", 1000);
  CHECK(a >= 0 && someip_host_got(&host, NBT_SOMEIP_OPEN, 0, 5));
  uint8_t request[32], answer[32];
  const size_t size = someip_request(request, 0x0002, 0x2a);
  CHECK(write(a, request, 5) == 5);
  usleep(20000);
  CHECK(write(a, request + 5, size - 5) == static_cast<ssize_t>(size - 5));
  CHECK(someip_host_got(&host, NBT_SOMEIP_SEND, 0, static_cast<long>(size)));
  CHECK(someip_read(a, answer, size) == static_cast<ssize_t>(size));
  CHECK(answer[14] == 0x80 && answer[16] == 0x2a && !memcmp(answer, request, 14));

  // Refusals: not in the policy, unreachable, no answer in time.
  CHECK(someip.connect("radio", 1000) < 0 && errno == EACCES);
  CHECK(someip.connect("down", 1000) < 0 && errno == ECONNREFUSED);
  someip_forget(&host);
  CHECK(someip.connect("slow", 100) < 0 && errno == ETIMEDOUT);
  CHECK(someip_host_got(&host, NBT_SOMEIP_CLOSE, 1));  // let go
  CHECK(someip.connect("", 100) < 0 && errno == EINVAL);

  // Not a message: the link closes, both ways.
  someip_forget(&host);
  const int b = someip.connect("kombi", 1000);
  CHECK(b >= 0);
  const uint8_t junk[8] = {0xb0, 0x06, 0, 2, 0, 0, 0, 2};
  CHECK(write(b, junk, sizeof(junk)) == 8);
  CHECK(someip_host_got(&host, NBT_SOMEIP_CLOSE, 1));
  CHECK(someip_read(b, answer, 1) == 0);
  close(b);

  // The unit ends link 0: the application reads the end.
  uint8_t closed[8];
  const int n = nbt_someip_wire_encode(NBT_SOMEIP_CLOSED, 0, NBT_SOMEIP_ENDED, NULL, 0, closed,
                                       sizeof(closed));
  CHECK(n > 0 && send(pair[1], closed, static_cast<size_t>(n), 0) == n);
  CHECK(someip_read(a, answer, 1) == 0);
  close(a);

  // The application closes its end: the manager is told.
  someip_forget(&host);
  const int c = someip.connect("kombi", 1000);
  CHECK(c >= 0);
  close(c);
  CHECK(someip_host_got(&host, NBT_SOMEIP_CLOSE, 0));

  // Last words on link 7, whatever came before.
  someip_forget(&host);
  uint8_t first[32], second[32];
  const uint8_t* messages[] = {first, second};
  const size_t sizes[] = {someip_request(first, 0x0010, 1), someip_request(second, 0x0010, 2)};
  CHECK(someip.send_now("kombi", messages, sizes, 2));
  CHECK(someip_host_got(&host, NBT_SOMEIP_CLOSE, 7) && someip_host_got(&host, NBT_SOMEIP_OPEN, 7));
  int sends = 0;
  for (int tries = 0; tries < 100 && sends < 2; ++tries) {
    usleep(10000);
    pthread_mutex_lock(&host.mutex);
    sends = 0;
    for (int i = 0; i < host.count; ++i)
      sends += host.kinds[i] == NBT_SOMEIP_SEND && host.links[i] == 7;
    pthread_mutex_unlock(&host.mutex);
  }
  CHECK(sends == 2);

  // Seven links at most.
  int links[7];
  for (int i = 0; i < 7; ++i) {
    links[i] = -1;
    for (int tries = 0; tries < 100 && links[i] < 0; ++tries) {
      links[i] = someip.connect("kombi", 1000);
      if (links[i] < 0) usleep(10000);  // closed links free up on the thread
    }
    CHECK(links[i] >= 0);
  }
  CHECK(someip.connect("kombi", 100) < 0 && errno == EMFILE);
  someip_forget(&host);
  someip.stop();
  CHECK(!someip.available() && someip_host_got(&host, NBT_SOMEIP_CLOSE, 6));
  CHECK(someip_read(links[0], answer, 1) == 0);
  for (int i = 0; i < 7; ++i) close(links[i]);
  host.stop = true;
  pthread_join(thread, NULL);
  pthread_mutex_destroy(&host.mutex);
  close(pair[1]);
  unsetenv("NBT_SOMEIP_FD");
  ++g_tests_run;
}

// A manager's side of `dsi`: "A.Gap" opens and attaches at once, a request
// comes back as DATA (id | 0x80000000, its bytes), request 0x14 is refused,
// "A.Slow" never answers, anything else is not in the policy.
struct FakeDsiHost {
  int fd;
  volatile bool stop;
  volatile int closes;
};

void* fake_dsi_host(void* arg) {
  FakeDsiHost* h = static_cast<FakeDsiHost*>(arg);
  static uint8_t data[NBT_DSI_WIRE_MAX + 1], out[NBT_DSI_WIRE_MAX];
  while (!h->stop) {
    struct pollfd p = {h->fd, POLLIN, 0};
    if (poll(&p, 1, 20) <= 0) continue;
    const ssize_t n = recv(h->fd, data, sizeof(data), 0);
    nbt_dsi_datagram d;
    if (n <= 0 || nbt_dsi_wire_decode(data, static_cast<size_t>(n), &d)) continue;
    int m = -1, m2 = -1;
    uint8_t second[16];
    if (d.kind == NBT_DSI_OPEN) {
      if (d.size == 5 && !memcmp(d.body, "A.Gap", 5)) {
        m = nbt_dsi_wire_encode(NBT_DSI_OPENED, d.client, NBT_DSI_OK, 0, 0, 0, NULL, 0, out,
                                sizeof(out));
        m2 = nbt_dsi_wire_encode(NBT_DSI_ATTACHED, d.client, 0, 0, 0, 0, NULL, 0, second,
                                 sizeof(second));
      } else if (!(d.size == 6 && !memcmp(d.body, "A.Slow", 6))) {
        m = nbt_dsi_wire_encode(NBT_DSI_OPENED, d.client, NBT_DSI_UNDECLARED, 0, 0, 0, NULL, 0, out,
                                sizeof(out));
      }
    } else if (d.kind == NBT_DSI_REQUEST && d.id == 0x14) {
      m = nbt_dsi_wire_encode(NBT_DSI_REFUSED, d.client, NBT_DSI_NO_REQUEST, d.id, 0, 0, NULL, 0,
                              out, sizeof(out));
    } else if (d.kind == NBT_DSI_REQUEST || d.kind == NBT_DSI_NOTIFY) {
      m = nbt_dsi_wire_encode(NBT_DSI_DATA, d.client, 0, d.id | 0x80000000u, 0x101, 7, d.body,
                              d.size, out, sizeof(out));
    } else if (d.kind == NBT_DSI_CLOSE) {
      ++h->closes;
    }
    if (m > 0) CHECK(send(h->fd, out, static_cast<size_t>(m), 0) == m);
    if (m2 > 0) CHECK(send(h->fd, second, static_cast<size_t>(m2), 0) == m2);
  }
  return NULL;
}

struct DsiSeen {
  pthread_mutex_t mutex;
  int attached, messages, refused;
  uint32_t id, type, sequence, refused_id;
  unsigned reason;
  uint8_t body[16];
  size_t size;
};

void dsi_attached(int, void* user) {
  DsiSeen* s = static_cast<DsiSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->attached;
  pthread_mutex_unlock(&s->mutex);
}

void dsi_message(int, uint32_t type, uint32_t id, uint32_t sequence, const uint8_t* body,
                 size_t size, void* user) {
  DsiSeen* s = static_cast<DsiSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->messages;
  s->type = type;
  s->id = id;
  s->sequence = sequence;
  s->size = size < sizeof(s->body) ? size : sizeof(s->body);
  if (s->size) memcpy(s->body, body, s->size);
  pthread_mutex_unlock(&s->mutex);
}

void dsi_refused(int, unsigned reason, uint32_t id, void* user) {
  DsiSeen* s = static_cast<DsiSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->refused;
  s->reason = reason;
  s->refused_id = id;
  pthread_mutex_unlock(&s->mutex);
}

// Waits up to a second for `*counter` to reach `want`.
bool dsi_wait(DsiSeen* s, const int* counter, int want) {
  for (int tries = 0; tries < 100; ++tries) {
    pthread_mutex_lock(&s->mutex);
    const bool done = *counter >= want;
    pthread_mutex_unlock(&s->mutex);
    if (done) return true;
    usleep(10000);
  }
  return false;
}

void test_dsi() {
  using nbt::app::Dsi;
  unsetenv("NBT_DSI_FD");
  DsiSeen seen;
  memset(&seen, 0, sizeof(seen));
  pthread_mutex_init(&seen.mutex, NULL);
  Dsi::Handlers handlers;
  memset(&handlers, 0, sizeof(handlers));
  handlers.attached = dsi_attached;
  handlers.message = dsi_message;
  handlers.refused = dsi_refused;
  handlers.user = &seen;
  Dsi none;
  CHECK(!none.init() && !none.available());
  CHECK(none.open("A.Gap", handlers, 100) < 0 && errno == ENOTCONN);
  int pair[2];
  CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  char number[16];
  snprintf(number, sizeof(number), "%d", pair[0]);
  setenv("NBT_DSI_FD", number, 1);
  FakeDsiHost host;
  memset(&host, 0, sizeof(host));
  host.fd = pair[1];
  pthread_t thread;
  CHECK(pthread_create(&thread, NULL, fake_dsi_host, &host) == 0);
  Dsi dsi;
  CHECK(dsi.init() && dsi.available());
  const int gap = dsi.open("A.Gap", handlers, 1000);
  CHECK(gap == 0 && dsi_wait(&seen, &seen.attached, 1));
  const uint8_t body[3] = {1, 2, 3};
  CHECK(dsi.request(gap, 0x13, body, 3) && dsi_wait(&seen, &seen.messages, 1));
  pthread_mutex_lock(&seen.mutex);
  CHECK(seen.id == 0x80000013u && seen.type == 0x101 && seen.sequence == 7 && seen.size == 3 &&
        !memcmp(seen.body, body, 3));
  pthread_mutex_unlock(&seen.mutex);
  CHECK(dsi.notify(gap, 0x80000001u) && dsi_wait(&seen, &seen.messages, 2));
  CHECK(dsi.request(gap, 0x14, NULL, 0) && dsi_wait(&seen, &seen.refused, 1));
  CHECK(seen.reason == NBT_DSI_NO_REQUEST && seen.refused_id == 0x14);
  CHECK(dsi.open("B.Other", handlers, 1000) < 0 && errno == EACCES);
  CHECK(dsi.open("A.Slow", handlers, 100) < 0 && errno == ETIMEDOUT);
  CHECK(dsi.open("A.B.C", handlers, 100) < 0 && errno == EINVAL);  // the manager's codec refuses it
  CHECK(dsi.open("", handlers, 100) < 0 && errno == EINVAL);
  for (int i = 1; i < 8; ++i) CHECK(dsi.open("A.Gap", handlers, 1000) == i);
  CHECK(dsi.open("A.Gap", handlers, 100) < 0 && errno == EMFILE);
  dsi.close(3);
  CHECK(dsi.open("A.Gap", handlers, 1000) == 3);
  CHECK(!dsi.request(8, 1, NULL, 0) && !dsi.request(-1, 1, NULL, 0));
  dsi.stop();
  CHECK(!dsi.available());
  for (int tries = 0; tries < 100 && host.closes < 10; ++tries) usleep(10000);
  CHECK(host.closes >= 10);  // the timed-out open, close(3) and the eight on stop()
  host.stop = true;
  pthread_join(thread, NULL);
  close(pair[1]);
  pthread_mutex_destroy(&seen.mutex);
  unsetenv("NBT_DSI_FD");
  ++g_tests_run;
}

void test_bridge_16() {
  char dir[64], hold_path[128], state_path[128], value_path[160], fd_text[16];
  make_temp_dir(dir, sizeof(dir), "bridge16");
  snprintf(hold_path, sizeof(hold_path), "%s/hold", dir);
  snprintf(state_path, sizeof(state_path), "%s/state", dir);
  const int hold = open(hold_path, O_RDWR | O_CREAT, 0600);
  CHECK(hold >= 3);
  snprintf(fd_text, sizeof(fd_text), "%d", hold);
  setenv("NBT_LAUNCH", "user", 1);
  setenv("NBT_BRIDGE_CAPS", "hold,car-data,net", 1);
  setenv("NBT_HOLD_FD", fd_text, 1);
  setenv("NBT_HOLD_STATE", state_path, 1);
  setenv("NBT_NET", "tcp:5277@uap0+wfd0", 1);
  setenv("NBT_CDS_DIR", dir, 1);
  char name[] = "app";
  char* argv[] = {name, NULL};
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0);
    CHECK(!lc.is_service());
    CHECK(!strcmp(lc.net_rules(), "tcp:5277@uap0+wfd0"));
    CHECK(lc.request_hold(Lifecycle::kHold));
    char text[32] = "";
    CHECK(pread(hold, text, sizeof(text) - 1, 0) == 7 && !strcmp(text, "1 hold\n"));
    CHECK(lc.request_hold(Lifecycle::kPeek));
    memset(text, 0, sizeof(text));
    CHECK(pread(hold, text, sizeof(text) - 1, 0) == 7 && !strcmp(text, "2 peek\n"));
    uint64_t seq = 0;
    CHECK(lc.hold_state(&seq) == 0);
    const int state = open(state_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    CHECK(state >= 0 && write(state, "5 aside\n", 8) == 8 && close(state) == 0);
    CHECK(lc.hold_state(&seq) == 2 && seq == 5);
    /* Not granted `panel`: no surfaces. */
    CHECK(!lc.panel_surfaces(NULL, NULL, NULL));
    lc.close_fds(); /* closes the hold descriptor */
  }
  /* The panel (bridge 1.17): with `hold` and `panel`, three surfaces. */
  const int again = open(hold_path, O_RDWR);
  CHECK(again >= 0 && (again == hold || (dup2(again, hold) == hold && close(again) == 0)));
  setenv("NBT_BRIDGE_CAPS", "hold,panel", 1);
  setenv("NBT_PANEL", "1282,1281,1283", 1);
  {
    Lifecycle lc;
    int picture = 0, overlay = 0, bar = 0;
    CHECK(lc.init(1, argv) == 0 && lc.panel_surfaces(&picture, &overlay, &bar) && picture == 1282 &&
          overlay == 1281 && bar == 1283);
  }
  setenv("NBT_PANEL", "1282,0,0", 1);
  {
    Lifecycle lc;
    int picture = 0, overlay = -1, bar = -1;
    CHECK(lc.init(1, argv) == 0 && lc.panel_surfaces(&picture, &overlay, &bar) &&
          picture == 1282 && overlay == 0 && bar == 0);
  }
  const char* const bad_panels[] = {"1282,0,1283", "1282,1281,0", "1282,1281", "1282,1281,1283,1", "0,1281,1283",
                                    "1282,1281,70000", "1282,1281,1283x"};
  for (unsigned i = 0; i < sizeof(bad_panels) / sizeof(bad_panels[0]); ++i) {
    setenv("NBT_PANEL", bad_panels[i], 1);
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && !lc.panel_surfaces(NULL, NULL, NULL));
  }
  setenv("NBT_PANEL", "1282,1281,1283", 1);
  setenv("NBT_BRIDGE_CAPS", "panel", 1); /* no hold */
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && !lc.panel_surfaces(NULL, NULL, NULL));
  }
  unsetenv("NBT_PANEL");
  close(hold);
  setenv("NBT_BRIDGE_CAPS", "hold,car-data,net", 1);
  CarData cars;
  CHECK(cars.init());
  char value[201];
  uint64_t seq = 0;
  CHECK(!cars.read("driving.gear", value, sizeof(value), &seq));
  snprintf(value_path, sizeof(value_path), "%s/nbt-bridge1-cds-driving.gear", dir);
  const int fd = open(value_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(fd >= 0 && write(fd, "3 {\"gear\":2}\n", 13) == 13 && close(fd) == 0);
  CHECK(cars.read("driving.gear", value, sizeof(value), &seq) && seq == 3 &&
        !strcmp(value, "{\"gear\":2}"));
  CHECK(!cars.read("../driving.gear", value, sizeof(value), &seq));
  CHECK(!cars.read("driving.gear", value, 4, &seq)); /* too small */
  /* An application's service (bridge 1.9): `service` without `show`. */
  setenv("NBT_BRIDGE_CAPS", "show,service", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && !lc.is_service());
  }
  setenv("NBT_BRIDGE_CAPS", "car-data,service", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && lc.is_service());
  }
  /* Without the grants: nothing. */
  setenv("NBT_BRIDGE_CAPS", "", 1);
  {
    Lifecycle lc;
    CHECK(lc.init(1, argv) == 0 && !lc.request_hold(Lifecycle::kHold) && !lc.net_rules()[0]);
  }
  unsetenv("NBT_HOLD_FD");
  unsetenv("NBT_HOLD_STATE");
  unsetenv("NBT_NET");
  unsetenv("NBT_CDS_DIR");
  unsetenv("NBT_BRIDGE_CAPS");
  unsetenv("NBT_LAUNCH");
}

}  // namespace

int bridge_tests() {
  test_bridge_16();
  test_diag();
  test_someip();
  test_dsi();
  test_companion();
  return g_tests_run;
}
