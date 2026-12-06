// SPDX-License-Identifier: MPL-2.0
// What the SDK's unit test files share (tests/sdk_test*.cpp): CHECK, a
// count of the suites run in each file, and small helpers.
#ifndef NBT_TESTS_SDK_TEST_HPP
#define NBT_TESTS_SDK_TEST_HPP

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/audio_a2i.hpp"
#include "nbt/app/audio_mix.hpp"
#include "nbt/app/audio_pcm.hpp"
#include "nbt/app/audio_mixer.hpp"
#include "nbt/app/audio_route.hpp"
#include "nbt/app/back_gesture.hpp"
#include "nbt/app/bridge.hpp"
#include "nbt/app/child.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/completion.hpp"
#include "nbt/app/input_mixer.hpp"
#include "nbt/app/car_data.hpp"
#include "nbt/app/companion.hpp"
#include "nbt/app/diag.hpp"
#include "nbt/diag_wire.h"
#include "nbt/someip_wire.h"
#include "nbt/dsi_wire.h"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/app/parse.hpp"
#include "nbt/app/payload.h"
#include "nbt/app/settings.hpp"
#include "nbt/app/someip.hpp"
#include "nbt/app/dsi.hpp"
#include "nbt/app/version.hpp"
#include "nbt/app/video.hpp"
#include "nbt/controller/input.hpp"
#include "nbt/gamepad/input.hpp"
#include "nbt/gles2/gles2_compat.h"
#include "nbt/gles2/gles2_matrix.h"
#include "../src/audio_voice.hpp"

using namespace nbt::app;

// Each returns the suites it ran.
int video_tests();      // video_test.cpp
int accessory_tests();  // accessory_test.cpp
int car_link_tests();   // car_link_test.cpp
int audio_tests();      // sdk_test_audio.cpp: the mixer library, A2I, the audio route
int bridge_tests();     // sdk_test_bridge.cpp: companion, diag, SOME/IP, DSI, bridge 1.6
int mix_tests();        // sdk_test_mix.cpp: NBT Manager's mixer and its clients

namespace {

int g_tests_run = 0;

#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      exit(1);                                                        \
    }                                                                 \
  } while (0)

inline bool nearf(float a, float b, float eps = 1e-4f) {
  return fabsf(a - b) <= eps;
}

struct Recorded : public InputSink {
  InputAction items[64];
  int count;
  Recorded() : count(0) {}
  void clear() { count = 0; }
  void on_action(const InputAction& action) {
    if (count < 64) items[count++] = action;
  }
};

inline void make_temp_dir(char* path, size_t size, const char* name) {
  snprintf(path, size, "/tmp/nbt-sdk-%s-XXXXXX", name);
  CHECK(mkdtemp(path) != NULL);
}

inline void write_file(const char* path, const char* text, mode_t mode) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
  CHECK(fd >= 0);
  const size_t len = strlen(text);
  CHECK(write(fd, text, len) == static_cast<ssize_t>(len));
  CHECK(fchmod(fd, mode) == 0);
  CHECK(close(fd) == 0);
}

inline bool file_contains(const char* path, const char* text) {
  char buf[1024];
  FILE* in = fopen(path, "r");
  if (!in) return false;
  const size_t n = fread(buf, 1, sizeof(buf) - 1, in);
  fclose(in);
  buf[n] = '\0';
  return strstr(buf, text) != NULL;
}

}  // namespace

#endif  // NBT_TESTS_SDK_TEST_HPP
