// SPDX-License-Identifier: MPL-2.0
// NBT Manager's audio mixer and its client (nbt/app/audio_mix.hpp): the
// mixer runs as `nbt-runner --mixer`; modules and guests play through the
// runner, so this file is not in their SDK (module/module.mk).
#include "nbt/app/audio_mix.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <new>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "audio_voice.hpp"
#include "nbt/app/audio_pcm.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"

namespace nbt {
namespace app {
namespace {

const char kHello1[] = "NBTMIX1\n";
const char kHello2[] = "NBTMIX2\n";
// From the manager, when applications' audio connection changed: a mixer
// nobody plays through ends at once ("NBTMIXE 1\n"), so that the next
// application starts one with the new connection; a busy one stays ("0").
const char kHelloEnd[] = "NBTMIXE\n";
// From the manager's host while its application runs: keeps the mixer for an
// application that plays late; no output, no audio connection.
const char kHelloHold[] = "NBTMIXH\n";
// An application's voice prompts, and the microphone for a host.
const char kHelloPrompt[] = "NBTMIXP\n";
const char kHelloMic[] = "NBTMIXM\n";

bool parse_address(const char* text, struct sockaddr_in* out) {
  char host[32];
  unsigned port = 0;
  const char* colon = text ? strrchr(text, ':') : NULL;
  if (!colon || colon == text || static_cast<size_t>(colon - text) >= sizeof(host)) return false;
  memcpy(host, text, static_cast<size_t>(colon - text));
  host[colon - text] = 0;
  char* end = NULL;
  port = static_cast<unsigned>(strtoul(colon + 1, &end, 10));
  memset(out, 0, sizeof(*out));
  out->sin_family = AF_INET;
  out->sin_port = htons(static_cast<uint16_t>(port));
  return end && !*end && port > 0 && port < 65536 && inet_aton(host, &out->sin_addr);
}

bool send_all(int fd, const void* data, size_t size) {
  const char* p = static_cast<const char*>(data);
  while (size) {
    const ssize_t n = send(fd, p, size, MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    p += n;
    size -= static_cast<size_t>(n);
  }
  return true;
}

uint64_t monotonic_us() {
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
  return static_cast<uint64_t>(now.tv_sec) * 1000000u + static_cast<uint64_t>(now.tv_nsec) / 1000u;
}

// What waits for the output, per client:
//   version 2 (pull)  its target queued or asked for: kPullFrags fragments
//                     (11.6 ms), one more each time it starved, kPullFragsMax
//                     at most; the mixer asks for what is missing, kCreditMin
//                     frames at least
//   version 1 (push)  its ring topped up to kPushTarget (46 ms) each time the
//                     output takes from it, plus what waits in its socket
// The output itself queues what its level says (mix_level).
enum {
  kRingFrames = 8192,
  kPullFrags = 2,
  kPullFragsMax = 4,
  kCreditMin = kMixFragFrames / 2,
  kPushTarget = 2048,
  kSocketBuffer = 4096,
  kIdleCloseMs = 3000,
  kMixGreetTimeoutMs = 400,
};

const MixLevel kLevels[kMixLevels] = {{2, 3}, {3, 4}, {6, 8}, {10, 16}};

// One client: the record being read, then its frames waiting to be played.
// `parked`: a version 1 client the serving loop does not read (ring full).
struct Client {
  int fd;
  bool greeted, route, pull, parked;
  bool holder;  // "NBTMIXH": counts for staying, never for the output
  bool prompt;  // "NBTMIXP": prompts, through prompter_
  bool mic;     // "NBTMIXM": the microphone, from mic_
  uint8_t record[4 + kMixRecordMax];
  size_t have;
  int16_t ring[kRingFrames * 2];
  size_t head, used;  // frames
  size_t asked;       // version 2: asked for, not yet received
  size_t target;      // version 2: frames to keep queued or asked for
  bool played;        // the output has taken frames of it
  unsigned starved;   // version 2: times the output found it empty since
};

class Mixer {
 public:
  Mixer()
      : device_open_(false),
        route_(false),
        level_(0),
        grown_(0),
        grown_saved_(0),
        stalls_seen_(0),
        stall_count_(0),
        next_open_try_ms_(0),
        capture_path_(NULL),
        capture_(NULL),
        capture_stop_(false),
        output_started_(false),
        output_stop_(false),
        want_open_(false),
        want_route_(false),
        want_level_(0),
        want_open_seq_(0),
        want_reopen_seq_(0),
        output_open_(false),
        output_busy_(false),
        open_route_(false),
        open_level_(0),
        open_seq_(0),
        open_reopen_seq_(0),
        new_client_(false) {
    pthread_mutex_init(&mutex_, NULL);
    pthread_mutex_init(&output_mu_, NULL);
    pthread_cond_init(&output_cond_, NULL);
    memset(clients_, 0, sizeof(clients_));
    wake_[0] = wake_[1] = -1;
  }
  ~Mixer() {
    stop_output_worker();
    prompter_.stop();
    mic_.stop();
    for (Client*& c : clients_) drop(c);
    close_output();
    if (capture_) fclose(capture_);
    for (int fd : wake_) {
      if (fd >= 0) close(fd);
    }
    pthread_cond_destroy(&output_cond_);
    pthread_mutex_destroy(&output_mu_);
    pthread_mutex_destroy(&mutex_);
  }

  int serve(const char* address, unsigned idle_ms) {
    struct sockaddr_in where;
    if (!parse_address(address, &where)) return 1;
    unsetenv("NBT_AUDIO_MIXER");  // its own output is the device
    if (pipe(wake_) != 0) return 1;
    for (int fd : wake_) {
      (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
      (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    const int on = 1, buffer = kSocketBuffer;  // accepted sockets inherit it
    if (listener < 0 || setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) ||
        bind(listener, reinterpret_cast<struct sockaddr*>(&where), sizeof(where)) ||
        listen(listener, 8)) {
      const int code = errno == EADDRINUSE ? 3 : 1;
      if (listener >= 0) close(listener);
      return code;
    }
    (void)setsockopt(listener, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof(buffer));
    capture_path_ = getenv("NBT_MIX_CAPTURE");
    if (capture_path_ && capture_path_[0] && !(capture_ = fopen(capture_path_, "wb"))) {
      close(listener);
      return 1;
    }
    if (!capture_ && !start_output_worker()) {
      close(listener);
      return 1;
    }
    audio_thread_priority();  // asks and reads on the output's time
    state_ = mix_state_load();
    level_ = state_.level;
    mix_state_save(state_);  // there from the start, for who reads it
    log_info("mixer: serving %s, output level %d", address, level_);
    uint64_t quiet_since = monotonic_ms();  // no client
    uint64_t alone_since = quiet_since;     // no client, no hold
    while (true) {
      struct pollfd fds[2 + kMixClientsMax];
      Client* owner[2 + kMixClientsMax];
      nfds_t count = 0;
      fds[count] = {listener, POLLIN, 0};
      owner[count++] = NULL;
      fds[count] = {wake_[0], POLLIN, 0};  // the output took frames
      owner[count++] = NULL;
      for (Client* c : clients_) {
        if (c && (c->pull || wants_input(c))) {
          fds[count] = {c->fd, POLLIN, 0};
          owner[count++] = c;
        }
      }
      // Nothing to play: the listener and the holds wake it.
      const int ready = poll(fds, count, output_active() || connected() ? 100 : 1000);
      if (ready < 0 && errno != EINTR) break;
      for (nfds_t i = 0; ready > 0 && i < count; ++i) {
        if (!fds[i].revents) continue;
        if (owner[i]) {
          read_from(owner[i]);
        } else if (fds[i].fd == wake_[0]) {
          char drain[16];
          while (read(wake_[0], drain, sizeof(drain)) > 0) {
          }
        } else {
          accept_from(listener);
        }
      }
      const uint64_t now = monotonic_ms();
      const bool anyone = connected();
      if (anyone) quiet_since = now;
      if (anyone || held()) alone_since = now;
      for (int fd = mic_.take_broken(); fd >= 0; fd = mic_.take_broken()) {
        for (Client*& c : clients_) {
          if (c && c->mic && c->fd == fd) drop(c);
        }
      }
      tell_prompts();
      if (new_client_) {
        next_open_try_ms_ = 0;
        new_client_ = false;
      }
      update_output(anyone || prompter_.in_mix(), now, now - quiet_since);
      ask();
      if (ending_ || now - alone_since >= idle_ms) break;
    }
    stop_output_worker();
    close(listener);
    if (ending_) {
      log_info("mixer: asked to end");
    } else {
      log_info("mixer: no client or hold for %u ms, ending", idle_ms);
    }
    return 0;
  }

  static void render_entry(void* self, int16_t* out, int frames) {
    static_cast<Mixer*>(self)->render(out, frames);
  }

 private:
  bool wants_input(Client* c) {
    pthread_mutex_lock(&mutex_);
    const bool room = c->used < kPushTarget;
    c->parked = !room;
    pthread_mutex_unlock(&mutex_);
    return room;
  }

  bool connected() const {
    for (const Client* c : clients_) {
      if (c && c->greeted) return true;
    }
    return false;
  }

  bool held() const {
    for (const Client* c : clients_) {
      if (c && (c->holder || c->prompt || c->mic)) return true;
    }
    return false;
  }

  // To every prompt client, in order: each prompt over, where it played
  // ('D'), and each change of the navigation focus ('F').
  void tell_prompts() {
    char type = 0;
    int value = 0;
    while (prompter_.take_event(&type, &value)) {
      const uint8_t record[5] = {static_cast<uint8_t>(type), 0, 1, 0, static_cast<uint8_t>(value)};
      for (Client*& c : clients_) {
        if (!c || !c->prompt) continue;
        const ssize_t n = send(c->fd, record, sizeof(record), MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n != static_cast<ssize_t>(sizeof(record)) &&
            (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))) {
          drop(c);  // a part sent breaks the stream
        }
      }
    }
  }

  void accept_from(int listener) {
    const int fd = accept(listener, NULL, NULL);
    if (fd < 0) return;
    for (Client*& c : clients_) {
      if (!c) {
        c = new (std::nothrow) Client;
        if (!c) break;
        memset(c, 0, sizeof(*c));
        c->fd = fd;
        return;
      }
    }
    close(fd);  // full
  }

  void drop(Client*& c) {
    if (!c) return;
    pthread_mutex_lock(&mutex_);
    Client* gone = c;
    c = NULL;
    pthread_mutex_unlock(&mutex_);
    if (gone->mic) mic_.remove(gone->fd);
    if (gone->prompt) prompter_.end();  // what it sent of a prompt still plays
    close(gone->fd);
    delete gone;
  }

  Client*& slot(Client* c) {
    for (Client*& s : clients_) {
      if (s == c) return s;
    }
    return clients_[0];  // not reached
  }

  void read_from(Client* c) {
    if (c->holder || c->mic) {  // sends nothing more: its end, or a mistake
      char byte;
      if (recv(c->fd, &byte, 1, 0) != 0) log_info("mixer: a hold sent data; dropped");
      return drop(slot(c));
    }
    if (!c->greeted && !c->prompt) {  // "NBTMIX2\n" or "NBTMIX1\n"
      const size_t size = sizeof(kHello2) - 1;
      const ssize_t n = recv(c->fd, c->record + c->have, size - c->have, 0);
      if (n <= 0) return drop(slot(c));
      c->have += static_cast<size_t>(n);
      if (c->have < size) return;
      if (!memcmp(c->record, kHelloEnd, size)) {
        bool busy = false;
        for (const Client* other : clients_) busy = busy || (other && other != c && other->greeted);
        (void)send_all(c->fd, busy ? "NBTMIXE 0\n" : "NBTMIXE 1\n", 10);
        ending_ = !busy;
        return drop(slot(c));
      }
      if (!memcmp(c->record, kHelloHold, size)) {
        if (!send_all(c->fd, "NBTMIXH 1\n", 10)) return drop(slot(c));
        c->holder = true;
        c->have = 0;
        return;
      }
      if (!memcmp(c->record, kHelloPrompt, size)) {
        if (!prompter_.start() || !send_all(c->fd, "NBTMIXP 1\n", 10)) return drop(slot(c));
        c->prompt = true;
        c->have = 0;
        return;
      }
      if (!memcmp(c->record, kHelloMic, size)) {
        c->have = 0;
        c->mic = mic_.add(c->fd);  // it answers
        if (!c->mic) return drop(slot(c));
        return;
      }
      const bool pull = !memcmp(c->record, kHello2, size);
      if (!pull && memcmp(c->record, kHello1, size)) return drop(slot(c));
      char reply[32];
      const int length = snprintf(reply, sizeof(reply), "NBTMIX%d %d\n", pull ? 2 : 1, kMixRate);
      if (!send_all(c->fd, reply, static_cast<size_t>(length))) return drop(slot(c));
      pthread_mutex_lock(&mutex_);
      c->greeted = c->route = true;
      c->pull = pull;
      c->target = kPullFrags * kMixFragFrames;
      c->have = 0;
      pthread_mutex_unlock(&mutex_);
      new_client_ = true;
      return;
    }
    const size_t want =
        c->have < 4 ? 4 - c->have : 4 + (c->record[2] | c->record[3] << 8) - c->have;
    const ssize_t n = want ? recv(c->fd, c->record + c->have, want, 0) : 0;
    if (want && n <= 0) return drop(slot(c));
    c->have += static_cast<size_t>(n);
    const size_t length = c->have >= 4 ? (c->record[2] | c->record[3] << 8) : 0;
    if (c->have < 4 || length > kMixRecordMax || c->have < 4 + length) return;
    c->have = 0;
    if (c->prompt) return prompt_record(c, length);
    if (c->record[0] == 'R' && length == 1) {
      c->route = c->record[4] != 0;
    } else if (c->record[0] == 'P' && length % 4 == 0) {
      push(c, c->record + 4, length / 4);
    } else {
      drop(slot(c));
    }
  }

  // 'B' rate channels, 'P' frames, 'E'.
  void prompt_record(Client* c, size_t length) {
    const uint8_t* data = c->record + 4;
    if (c->record[0] == 'B' && length == 5) {
      const uint32_t rate = data[0] | data[1] << 8 | data[2] << 16 | static_cast<uint32_t>(data[3]) << 24;
      if (rate < 8000 || rate > 48000 || (data[4] != 1 && data[4] != 2)) return drop(slot(c));
      prompter_.begin(rate, data[4]);
    } else if (c->record[0] == 'P' && length % 2 == 0) {
      prompter_.push(data, length);
    } else if (c->record[0] == 'E' && length == 0) {
      prompter_.end();
    } else {
      drop(slot(c));
    }
  }

  // `frames` may sit at any address in the record: copied as bytes (the car
  // faults on a misaligned 16-bit load).
  void push(Client* c, const uint8_t* frames, size_t count) {
    pthread_mutex_lock(&mutex_);
    c->asked -= count < c->asked ? count : c->asked;
    for (size_t i = 0; i < count && c->used < kRingFrames; ++i, ++c->used) {
      const size_t at = (c->head + c->used) % kRingFrames;
      memcpy(&c->ring[2 * at], frames + 4 * i, 4);
    }
    pthread_mutex_unlock(&mutex_);
  }

  // Frames a version 2 client should be asked for now (under the mutex).
  static size_t lacking(const Client* c) {
    const size_t queued = c->used + c->asked;
    const size_t lack = queued < c->target ? c->target - queued : 0;
    return lack >= kCreditMin || (lack && !queued) ? lack : 0;
  }

  // Asks each version 2 client for what it lacks ('C', u32 LE frames).
  void ask() {
    for (Client*& c : clients_) {
      if (!c || !c->greeted || !c->pull) continue;
      pthread_mutex_lock(&mutex_);
      const size_t lack = lacking(c);
      pthread_mutex_unlock(&mutex_);
      if (!lack) continue;
      const uint8_t credit[8] = {'C',
                                 0,
                                 4,
                                 0,
                                 static_cast<uint8_t>(lack),
                                 static_cast<uint8_t>(lack >> 8),
                                 static_cast<uint8_t>(lack >> 16),
                                 static_cast<uint8_t>(lack >> 24)};
      const ssize_t n = send(c->fd, credit, sizeof(credit), MSG_NOSIGNAL | MSG_DONTWAIT);
      if (n == static_cast<ssize_t>(sizeof(credit))) {
        pthread_mutex_lock(&mutex_);
        c->asked += lack;
        pthread_mutex_unlock(&mutex_);
      } else if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
        drop(c);  // a part sent breaks the stream
      }
    }
  }

  // The output's thread. It wakes the serving loop when a client should be
  // asked for frames (version 2) or read again (version 1), so each client is
  // served as steadily as the output plays.
  void render(int16_t* out, int frames) {
    bool wake = false;
    pthread_mutex_lock(&mutex_);
    // A version 2 client that has played and cannot fill this fragment left
    // the output empty: after kMixStarvesToGrow times it is kept fuller.
    for (Client* c : clients_) {
      if (!c || !c->greeted || !c->pull) continue;
      if (c->used >= static_cast<size_t>(frames)) {
        c->played = true;
      } else if (c->played && ++c->starved >= kMixStarvesToGrow) {
        c->starved = 0;
        if (c->target < static_cast<size_t>(kPullFragsMax * kMixFragFrames)) {
          c->target += kMixFragFrames;
          ++grown_;
        }
      }
    }
    // A prompt: everything else lowered, and the prompt itself when it plays
    // in the mix.
    int32_t voice[kMixFragFrames], gain[kMixFragFrames];
    for (int i = 0, voiced = 0; i < frames; ++i) {
      if (i % kMixFragFrames == 0) {
        const int part = frames - i < kMixFragFrames ? frames - i : kMixFragFrames;
        voiced = prompter_.render(voice, gain, part);
      }
      int32_t left = 0, right = 0;
      for (Client* c : clients_) {
        if (!c || !c->used) continue;
        left += c->ring[2 * c->head];
        right += c->ring[2 * c->head + 1];
        c->head = (c->head + 1) % kRingFrames;
        --c->used;
      }
      if (voiced) {
        const int at = i % kMixFragFrames;
        left = static_cast<int32_t>((static_cast<int64_t>(left) * gain[at]) >> 16) + voice[at];
        right = static_cast<int32_t>((static_cast<int64_t>(right) * gain[at]) >> 16) + voice[at];
      }
      out[2 * i] = static_cast<int16_t>(left > 32767 ? 32767 : left < -32768 ? -32768 : left);
      out[2 * i + 1] = static_cast<int16_t>(right > 32767    ? 32767
                                            : right < -32768 ? -32768
                                                             : right);
    }
    for (Client* c : clients_) {
      if (!c || !c->greeted) continue;
      if (c->pull) {
        wake = wake || lacking(c);
      } else if (c->parked && c->used < kPushTarget) {
        c->parked = false;
        wake = true;
      }
    }
    pthread_mutex_unlock(&mutex_);
    const char byte = 1;
    if (wake && write(wake_[1], &byte, 1) < 0) {
      // full: the loop is already due to wake
    }
  }

  bool start_output_worker() {
    pthread_mutex_lock(&output_mu_);
    output_stop_ = false;
    const bool ok = pthread_create(&output_thread_, NULL, &Mixer::output_entry, this) == 0;
    output_started_ = ok;
    pthread_mutex_unlock(&output_mu_);
    return ok;
  }

  void stop_output_worker() {
    pthread_mutex_lock(&output_mu_);
    const bool join = output_started_;
    output_stop_ = true;
    want_open_ = false;
    pthread_cond_signal(&output_cond_);
    pthread_mutex_unlock(&output_mu_);
    if (join) {
      pthread_join(output_thread_, NULL);
      pthread_mutex_lock(&output_mu_);
      output_started_ = false;
      pthread_mutex_unlock(&output_mu_);
    }
  }

  bool output_active() {
    if (capture_) return device_open_;
    pthread_mutex_lock(&output_mu_);
    const bool active = output_open_ || want_open_ || output_busy_;
    pthread_mutex_unlock(&output_mu_);
    return active;
  }

  static void* output_entry(void* self) {
    static_cast<Mixer*>(self)->output_loop();
    return NULL;
  }

  void output_loop() {
    pthread_mutex_lock(&output_mu_);
    for (;;) {
      const bool stop = output_stop_;
      const bool close_now =
          output_open_ && (stop || !want_open_ || open_reopen_seq_ != want_reopen_seq_);
      const bool reopen =
          output_open_ && !stop && want_open_ && open_reopen_seq_ != want_reopen_seq_;
      const bool open_now = !output_open_ && !stop && want_open_ && open_seq_ != want_open_seq_;
      const bool set_route = output_open_ && !stop && want_open_ &&
                             open_reopen_seq_ == want_reopen_seq_ && open_route_ != want_route_;
      if (!close_now && !open_now && !set_route) {
        if (stop) break;
        pthread_cond_wait(&output_cond_, &output_mu_);
        continue;
      }
      const int level = want_level_;
      const bool route = want_route_;
      const unsigned seq = want_open_seq_;
      const unsigned rseq = want_reopen_seq_;
      output_busy_ = true;
      pthread_mutex_unlock(&output_mu_);

      bool opened = output_open_;
      if (close_now) {
        out_.close();
        opened = false;
        if (reopen) {
          opened = open_output(level, route);
          if (!opened) log_info("mixer: no audio output");
        }
      } else if (open_now) {
        opened = open_output(level, route);
        if (!opened) log_info("mixer: no audio output");
      } else if (set_route) {
        out_.set_route_wanted(route);
      }

      pthread_mutex_lock(&output_mu_);
      output_busy_ = false;
      output_open_ = opened;
      if (open_now || reopen) {
        open_level_ = level;
        open_route_ = route;
        open_seq_ = seq;
        open_reopen_seq_ = rseq;
        if (!opened && want_open_seq_ == seq) want_open_ = false;
      } else if (set_route) {
        open_route_ = route;
      }
      const char byte = 1;
      if (wake_[1] >= 0 && write(wake_[1], &byte, 1) < 0) {
        // full: the loop is already due to wake
      }
    }
    pthread_mutex_unlock(&output_mu_);
  }

  // The device opens with the first client and closes kIdleCloseMs after the last.
  void update_output(bool anyone, uint64_t now, uint64_t alone_ms) {
    bool route = prompter_.in_mix();
    for (const Client* c : clients_) route = route || (c && c->greeted && c->route);
    pthread_mutex_lock(&mutex_);
    const unsigned grown = grown_;
    pthread_mutex_unlock(&mutex_);
    if (grown != grown_saved_) {
      state_.grown += grown - grown_saved_;
      grown_saved_ = grown;
      mix_state_save(state_);
      log_info("mixer: a client's queue made longer (%u so far)", state_.grown);
    }
    if (capture_) {
      if (anyone && !device_open_) {
        device_open_ = start_capture();
        route_ = route;
        if (!device_open_) log_info("mixer: no audio output");
      } else if (device_open_ && !anyone && alone_ms >= kIdleCloseMs) {
        close_output();
      }
      return;
    }
    pthread_mutex_lock(&output_mu_);
    const bool settled = output_open_ && !output_busy_ && open_reopen_seq_ == want_reopen_seq_;
    pthread_mutex_unlock(&output_mu_);
    const bool step = settled && watch_stalls();
    pthread_mutex_lock(&output_mu_);
    bool wake_worker = false;
    if (step) {
      want_open_ = true;
      want_route_ = route;
      want_level_ = level_;
      ++want_reopen_seq_;
      wake_worker = true;
    }
    if (anyone) {
      if (!want_open_) {
        if (output_open_ || (!output_busy_ && now >= next_open_try_ms_)) {
          want_open_ = true;
          want_route_ = route;
          want_level_ = level_;
          ++want_open_seq_;
          next_open_try_ms_ = now + 1000;
          wake_worker = true;
        }
      } else if (want_route_ != route) {
        want_route_ = route;
        wake_worker = true;
      }
    } else if ((want_open_ || output_open_) && alone_ms >= kIdleCloseMs) {
      if (want_open_) {
        want_open_ = false;
        wake_worker = true;
      }
    }
    if (wake_worker) pthread_cond_signal(&output_cond_);
    pthread_mutex_unlock(&output_mu_);
  }

  bool open_output(int level, bool route) {
    const MixLevel cfg = mix_level(level);
    out_.set_fragment_frames(kMixFragFrames);
    out_.set_buffer_frags(cfg.frags);
    out_.set_a2i_buffers(cfg.a2i_buffers);
    stalls_seen_ = 0;
    stall_count_ = 0;
    return out_.open(kMixRate, &Mixer::render_entry, this, route);
  }

  // The output played kMixStallsToStep gaps within kMixStallWindowMs: it
  // queues too little for this car now. The next level, kept in the state
  // file, at the price of a moment's silence while the output opens again.
  bool watch_stalls() {
    const unsigned stalls = out_.stalls();
    if (stalls == stalls_seen_) return false;
    const uint64_t now = monotonic_ms();
    for (; stalls_seen_ != stalls; ++stalls_seen_) {
      stall_ms_[stall_count_ % kMixStallsToStep] = now;
      ++stall_count_;
      ++state_.gaps;
    }
    const bool step = stall_count_ >= kMixStallsToStep && level_ + 1 < kMixLevels &&
                      now - stall_ms_[stall_count_ % kMixStallsToStep] <= kMixStallWindowMs;
    if (step) state_.level = ++level_;
    mix_state_save(state_);
    log_info("mixer: the output played a gap (%u so far)", state_.gaps);
    if (!step) return false;
    log_info("mixer: the output played gaps, level %d from now on", level_);
    stalls_seen_ = 0;
    stall_count_ = 0;
    return true;
  }

  void close_output() {
    if (!device_open_) return;
    if (capture_) {
      capture_stop_ = true;
      pthread_join(capture_thread_, NULL);
    } else {
      out_.close();
    }
    device_open_ = false;
  }

  // Tests: the device's stand-in. Its own thread takes a fragment each time
  // the device would, at the mixer's rate, and writes it to the file; the
  // time of its first frame goes to <file>.t0.
  bool start_capture() {
    capture_stop_ = false;
    return pthread_create(&capture_thread_, NULL, &Mixer::capture_entry, this) == 0;
  }

  static void* capture_entry(void* self) {
    static_cast<Mixer*>(self)->capture_loop();
    return NULL;
  }

  void capture_loop() {
    int16_t buf[2 * kMixFragFrames];
    const uint64_t started = monotonic_us();
    char path[512];
    snprintf(path, sizeof(path), "%s.t0", capture_path_);
    FILE* t0 = fopen(path, "w");
    if (t0) {
      fprintf(t0, "%llu\n", static_cast<unsigned long long>(started));
      fclose(t0);
    }
    uint64_t produced = 0;
    while (!capture_stop_) {
      if ((produced + kMixFragFrames) * 1000000u > (monotonic_us() - started) * kMixRate) {
        usleep(500);
        continue;
      }
      render(buf, kMixFragFrames);
      fwrite(buf, 4, kMixFragFrames, capture_);
      produced += kMixFragFrames;
    }
    fflush(capture_);
  }

  pthread_mutex_t mutex_;
  pthread_mutex_t output_mu_;
  pthread_cond_t output_cond_;
  pthread_t output_thread_;
  int wake_[2];
  Client* clients_[kMixClientsMax];
  MixPrompter prompter_;
  MixMic mic_;
  AudioPcm out_;
  bool device_open_, route_;
  bool ending_ = false;
  int level_;
  MixState state_;                // what the state file holds
  unsigned grown_, grown_saved_;  // clients' queues made longer (grown_: under the mutex)
  unsigned stalls_seen_, stall_count_;
  uint64_t stall_ms_[kMixStallsToStep];  // the last gaps' times, a ring
  uint64_t next_open_try_ms_;
  const char* capture_path_;
  FILE* capture_;
  pthread_t capture_thread_;
  volatile bool capture_stop_;
  bool output_started_, output_stop_, want_open_, want_route_;
  int want_level_;
  unsigned want_open_seq_, want_reopen_seq_;
  bool output_open_, output_busy_, open_route_;
  int open_level_;
  unsigned open_seq_, open_reopen_seq_;
  bool new_client_;
};

// One connection, greeted in `version`: the socket, or -1.
// `retry_v1` is true only when the peer explicitly closed or rejected the v2
// greeting (an older mixer), never on connect failure or timeout.
int connect_version(const struct sockaddr_in& where, int version, int* rate, bool* retry_v1) {
  *retry_v1 = false;
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  const int buffer = kSocketBuffer, on = 1;  // little latency between the application and the mix
  if (fd < 0) return -1;
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof(buffer));
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
  const int saved_flags = fcntl(fd, F_GETFL);
  if (saved_flags < 0 || fcntl(fd, F_SETFL, saved_flags | O_NONBLOCK) != 0) {
    close(fd);
    return -1;
  }
  const uint64_t deadline = monotonic_ms() + kMixGreetTimeoutMs;
  if (connect(fd, reinterpret_cast<const struct sockaddr*>(&where), sizeof(where)) != 0) {
    if (errno != EINPROGRESS) {
      close(fd);
      return -1;
    }
    for (;;) {
      const uint64_t now = monotonic_ms();
      if (now >= deadline) {
        close(fd);
        return -1;
      }
      struct pollfd p = {fd, POLLOUT, 0};
      const int ready = poll(&p, 1, static_cast<int>(deadline - now));
      if (ready < 0 && errno == EINTR) continue;
      if (ready <= 0) {
        close(fd);
        return -1;
      }
      break;
    }
    int err = 0;
    socklen_t err_len = sizeof(err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
      close(fd);
      return -1;
    }
  }
  (void)fcntl(fd, F_SETFL, saved_flags);
  char reply[32];
  size_t have = 0;
  const char* hello = version == 2 ? kHello2 : kHello1;
  if (!send_all(fd, hello, sizeof(kHello1) - 1)) {
    close(fd);
    return -1;
  }
  while (have < sizeof(reply) - 1 && (!have || reply[have - 1] != '\n')) {
    const uint64_t now = monotonic_ms();
    if (now >= deadline) {
      close(fd);
      return -1;
    }
    struct pollfd p = {fd, POLLIN, 0};
    const int ready = poll(&p, 1, static_cast<int>(deadline - now));
    if (ready < 0 && errno == EINTR) continue;
    if (ready <= 0) {
      close(fd);
      return -1;
    }
    const ssize_t n = recv(fd, reply + have, 1, 0);
    if (n == 0) {
      *retry_v1 = true;
      break;
    }
    if (n < 0) {
      if (errno == EINTR) continue;
      if (errno == ECONNRESET) *retry_v1 = true;
      break;
    }
    have += static_cast<size_t>(n);
  }
  reply[have] = 0;
  int agreed = 0, value = 0;
  if (have && reply[have - 1] == '\n') {
    if (sscanf(reply, "NBTMIX%d %d\n", &agreed, &value) == 2 && agreed == version &&
        value >= 8000 && value <= 48000) {
      *rate = value;
      return fd;
    }
    *retry_v1 = true;
  }
  close(fd);
  return -1;
}

}  // namespace

// Version 2 first when asked; a mixer of an older SDK closes on its greeting,
// and version 1 follows. Timeouts and connection failures fail fast.
int mix_connect(const char* address, int* rate, bool* pull) {
  struct sockaddr_in where;
  if (!parse_address(address, &where) || !rate || !pull) return -1;
  if (*pull) {
    bool retry_v1 = false;
    const int fd = connect_version(where, 2, rate, &retry_v1);
    if (fd >= 0) return fd;
    if (!retry_v1) return -1;
    *pull = false;
  }
  bool unused = false;
  return connect_version(where, 1, rate, &unused);
}

// One send per record: a header sent alone would wait for its ACK (Nagle).
bool mix_send(int fd, char type, const void* data, uint16_t size) {
  if (size > kMixRecordMax) return false;
  uint8_t record[4 + kMixRecordMax];
  record[0] = static_cast<uint8_t>(type);
  record[1] = 0;
  record[2] = static_cast<uint8_t>(size);
  record[3] = static_cast<uint8_t>(size >> 8);
  if (size) memcpy(record + 4, data, size);
  return send_all(fd, record, 4u + size);
}

MixPrompts::MixPrompts() : fd_(-1), have_(0), focus_head_(0), focus_count_(0) {
  memset(played_, 0, sizeof(played_));
}

MixPrompts::~MixPrompts() {
  close();
}

bool MixPrompts::open() {
  const char* address = getenv("NBT_AUDIO_MIXER");
  return address && address[0] && open(address);
}

bool MixPrompts::open(const char* address) {
  close();
  struct sockaddr_in where;
  if (!parse_address(address, &where)) return false;
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  const int on = 1;
  if (fd < 0) return false;
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
  (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
  char reply[16];
  size_t have = 0;
  if (connect(fd, reinterpret_cast<const struct sockaddr*>(&where), sizeof(where)) ||
      !send_all(fd, kHelloPrompt, sizeof(kHelloPrompt) - 1)) {
    ::close(fd);
    return false;
  }
  const uint64_t deadline = monotonic_ms() + 1000;
  while (have < sizeof(reply) - 1 && (!have || reply[have - 1] != '\n')) {
    const uint64_t now = monotonic_ms();
    struct pollfd p = {fd, POLLIN, 0};
    if (now >= deadline || poll(&p, 1, static_cast<int>(deadline - now)) <= 0) break;
    const ssize_t n = recv(fd, reply + have, 1, 0);
    if (n <= 0) break;
    have += static_cast<size_t>(n);
  }
  reply[have] = 0;
  if (strcmp(reply, "NBTMIXP 1\n")) {  // an older mixer closes on the greeting
    ::close(fd);
    return false;
  }
  fd_ = fd;
  have_ = 0;
  memset(played_, 0, sizeof(played_));
  return true;
}

bool MixPrompts::send(char type, const void* data, size_t size) {
  if (fd_ < 0) return false;
  read_done();  // the mixer's records never fill its socket
  if (fd_ >= 0 && mix_send(fd_, type, data, static_cast<uint16_t>(size))) return true;
  close();
  return false;
}

bool MixPrompts::begin(int rate, int channels) {
  const uint8_t record[5] = {static_cast<uint8_t>(rate), static_cast<uint8_t>(rate >> 8),
                             static_cast<uint8_t>(rate >> 16), static_cast<uint8_t>(rate >> 24),
                             static_cast<uint8_t>(channels)};
  return send('B', record, sizeof(record));
}

bool MixPrompts::write(const void* pcm, size_t bytes) {
  const uint8_t* at = static_cast<const uint8_t*>(pcm);
  bytes &= ~static_cast<size_t>(1);
  while (bytes) {
    const size_t part = bytes < kMixRecordMax ? bytes : kMixRecordMax & ~3u;
    if (!send('P', at, part)) return false;
    at += part;
    bytes -= part;
  }
  return true;
}

bool MixPrompts::end() {
  return send('E', NULL, 0);
}

unsigned MixPrompts::played(int where) {
  read_done();
  return where >= 0 && where < 3 ? played_[where] : 0;
}

int MixPrompts::take_focus() {
  read_done();
  if (!focus_count_) return -1;
  const int focus = focus_[focus_head_];
  focus_head_ = (focus_head_ + 1) % kFocusQueue;
  --focus_count_;
  return focus;
}

// The mixer's 'D' and 'F' records waiting, without blocking. Others of the
// same shape are skipped: a later mixer's.
void MixPrompts::read_done() {
  while (fd_ >= 0) {
    const ssize_t n = recv(fd_, in_ + have_, 5 - have_, MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      close();
      return;
    }
    if (n < 0) return;
    have_ += static_cast<size_t>(n);
    if (have_ < 5) continue;
    have_ = 0;
    if (in_[0] == 'D' && in_[2] == 1 && in_[4] < 3) ++played_[in_[4]];
    if (in_[0] == 'F' && in_[2] == 1 && in_[4] <= kMixFocusReturning) {
      if (focus_count_ == kFocusQueue) {  // not taken: the oldest goes
        focus_head_ = (focus_head_ + 1) % kFocusQueue;
        --focus_count_;
      }
      focus_[(focus_head_ + focus_count_) % kFocusQueue] = in_[4];
      ++focus_count_;
    }
  }
}

void MixPrompts::close() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
  have_ = 0;
  focus_head_ = focus_count_ = 0;
}

MixLevel mix_level(int level) {
  return kLevels[level < 0 ? 0 : level >= kMixLevels ? kMixLevels - 1 : level];
}

const char* mix_state_path() {
  const char* path = getenv("NBT_MIX_STATE");
  if (path && path[0]) return path;
#ifdef __QNXNTO__
  return "/dev/shmem/nbt-mixer-level";
#else
  return NULL;
#endif
}

MixState mix_state_load() {
  const char* path = mix_state_path();
  FILE* in = path ? fopen(path, "r") : NULL;
  MixState state = {0, 0, 0};
  if (in) {
    const int fields = fscanf(in, "%d %u %u", &state.level, &state.gaps, &state.grown);
    if (fields < 1 || state.level < 0 || state.level >= kMixLevels) state.level = 0;
    if (fields < 2) state.gaps = 0;
    if (fields < 3) state.grown = 0;
    fclose(in);
  }
  return state;
}

void mix_state_save(const MixState& state) {
  const char* path = mix_state_path();
  FILE* out = path ? fopen(path, "w") : NULL;
  if (!out) return;
  fprintf(out, "%d %u %u\n", state.level, state.gaps, state.grown);
  fclose(out);
}

int mix_state_read() {
  return mix_state_load().level;
}

void mix_state_write(int level) {
  MixState state = mix_state_load();
  state.level = level;
  mix_state_save(state);
}

int mix_serve(const char* address, unsigned idle_ms) {
  Mixer* mixer = new (std::nothrow) Mixer;  // its client rings are large: not on the stack
  if (!mixer) return 1;
  const int result = mixer->serve(address, idle_ms);
  delete mixer;
  return result;
}

}  // namespace app
}  // namespace nbt
