// SPDX-License-Identifier: MPL-2.0
// What the mixer (audio_mix.cpp) and its clients (audio_mix_client.cpp)
// share: the greetings and the socket helpers.
#ifndef NBT_SRC_AUDIO_MIX_INTERNAL_HPP
#define NBT_SRC_AUDIO_MIX_INTERNAL_HPP

#include <netinet/in.h>
#include <stddef.h>

namespace nbt {
namespace app {
namespace mixwire {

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

enum { kSocketBuffer = 4096, kMixGreetTimeoutMs = 400 };

// "a.b.c.d:port".
bool parse_address(const char* text, struct sockaddr_in* out);
// Every byte, or false.
bool send_all(int fd, const void* data, size_t size);

}  // namespace mixwire
}  // namespace app
}  // namespace nbt

#endif  // NBT_SRC_AUDIO_MIX_INTERNAL_HPP
