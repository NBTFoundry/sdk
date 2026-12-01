/* SPDX-License-Identifier: MPL-2.0 */
/* nbt-asound.so under QNX 6.5 SP1's loader (make vm-asound): it opens with
 * dlopen as a program would load its libasound, every function such a
 * program asks for resolves, and an open with no output (NBT_NO_AUDIO=1)
 * fails cleanly with -ENODEV. */
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/asoundlib.h>

typedef int (*OpenPreferredFn)(snd_pcm_t**, int*, int*, int);
typedef const char* (*StrerrorFn)(int);

int main(int argc, char** argv) {
  static const char* const names[] = {"snd_pcm_open",          "snd_pcm_open_preferred",
                                      "snd_pcm_close",         "snd_pcm_plugin_info",
                                      "snd_pcm_plugin_params", "snd_pcm_plugin_setup",
                                      "snd_pcm_plugin_status", "snd_pcm_plugin_prepare",
                                      "snd_pcm_plugin_write",  "snd_pcm_plugin_flush",
                                      "snd_strerror"};
  const unsigned count = sizeof(names) / sizeof(names[0]);
  if (argc != 2) return 2;
  void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    printf("asound-probe: dlopen %s failed: %s\n", argv[1], dlerror());
    return 1;
  }
  for (unsigned i = 0; i < count; ++i) {
    if (!dlsym(lib, names[i])) {
      printf("asound-probe: %s has no %s\n", argv[1], names[i]);
      return 1;
    }
  }
  setenv("NBT_NO_AUDIO", "1", 1);
  OpenPreferredFn open_preferred = (OpenPreferredFn)dlsym(lib, "snd_pcm_open_preferred");
  StrerrorFn error_text = (StrerrorFn)dlsym(lib, "snd_strerror");
  snd_pcm_t* pcm = NULL;
  int card = -1, device = -1;
  const int rc = open_preferred(&pcm, &card, &device, SND_PCM_OPEN_PLAYBACK);
  printf("asound-probe: %u functions, open without output: %d (%s)\n", count, rc, error_text(rc));
  dlclose(lib);
  return rc == -ENODEV && !pcm ? 0 : 1;
}
