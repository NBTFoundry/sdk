/* SPDX-License-Identifier: MPL-2.0 */
/* OpenGL ES for softfp payloads on a hard-float system (nbt/host_abi.h,
 * NBT_HOST_CALL). Generated: tools/gen_gl_stream.py. */
#ifndef NBT_RUNNER_GL_SOFTFP_H
#define NBT_RUNNER_GL_SOFTFP_H

#include "nbt/host_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The entry point to give a payload for the driver's `name`: a wrapper where
 * it takes floats, else the driver's own; NULL where there is no wrapper. */
void* nbtgl_softfp(const char* name, void* driver);

#ifdef __cplusplus
}
#endif

#endif
