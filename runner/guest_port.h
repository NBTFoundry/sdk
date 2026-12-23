/* SPDX-License-Identifier: MPL-2.0 */
/* What the guest server (guest_server.c) needs of the system: starting the
 * guest and carrying its requests. QNX: messages on a channel
 * (guest_port_qnx.c). Linux: a socket pair (guest_port_linux.cpp). One guest
 * at a time. */
#ifndef NBT_RUNNER_GUEST_PORT_H
#define NBT_RUNNER_GUEST_PORT_H

#include <stddef.h>
#include <sys/types.h>

#include "nbt/guest_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { GUEST_ARENA_FD = 4 }; /* the arena's descriptor in the guest */
#define GUEST_MSG_MAX (sizeof(nbt_guest_req) + NBT_GUEST_MAX_PAYLOAD + NBT_GUEST_MAX_TEXT)

/* Opens the connection; `spec` gets the guest's NBT_GUEST_* variable for it.
 * 0, or -1 (said why). */
int guest_port_open(char* spec, size_t size);
/* The guest with standard input, output and error, the connection and the
 * arena, nothing else open: its process, or -1 with errno. */
pid_t guest_port_spawn(const char* path, char* const argv[], char* const envp[], int arena);
/* The next request, waited for at most 200 ms: its length; 0 when none came;
 * -1 when none can come any more (said why). */
int guest_port_receive(void* buf, size_t size, pid_t guest);
/* Answers the request received last. */
void guest_port_reply(const nbt_guest_rep* rep, const void* out, size_t len);
void guest_port_refuse(void); /* malformed */
void guest_port_close(void);

#ifdef __cplusplus
}
#endif

#endif
