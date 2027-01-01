/* SPDX-License-Identifier: MPL-2.0 */
/* One slow file call of a module or a guest must not silence it: a guest's calls are all served
 * by one thread, so a save thread's sync held back the loop's heartbeat, and a module's page turn
 * that saves a choice runs on its loop. Every file and folder call of `host` gets a
 * Lifecycle::Beat around it. After runner_sys_fill(). */
#ifndef NBT_RUNNER_HOST_FILES_H
#define NBT_RUNNER_HOST_FILES_H

#include "nbt/app/lifecycle.hpp"
#include "nbt/host_abi.h"

void runner_files_beat(nbt_host_v1* host, const nbt::app::Lifecycle& lifecycle);

#endif
