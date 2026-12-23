// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_RUNNER_FAKE_CHANNELS_HPP
#define NBT_RUNNER_FAKE_CHANNELS_HPP

#include "nbt/host_abi.h"

/* NBT_RUNNER_FAKE_CHANNELS=1: replaces the diagnostics and head-up display
 * channels by ones that answer here, for tests on a system with no manager
 * (nor sockets, as the QNX VM). */
void runner_fake_channels(nbt_host_v1* host);

#endif
