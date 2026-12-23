/* SPDX-License-Identifier: MPL-2.0 */
/* The guest's connection on QNX (guest_port.h): a channel of the runner's. */
#include <errno.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "guest_port.h"

static int g_chid = -1;
static int g_rcvid;

int guest_port_open(char* spec, size_t size) {
  g_chid = ChannelCreate(_NTO_CHF_DISCONNECT);
  if (g_chid < 0) {
    printf("runner: ChannelCreate failed: %s\n", strerror(errno));
    return -1;
  }
  snprintf(spec, size, "NBT_GUEST_CHANNEL=%d/%d", (int)getpid(), g_chid);
  return 0;
}

pid_t guest_port_spawn(const char* path, char* const argv[], char* const envp[], int arena) {
  int fd_map[GUEST_ARENA_FD + 1] = {0, 1, 2, SPAWN_FDCLOSED, arena};
  struct inheritance inherit;
  memset(&inherit, 0, sizeof(inherit));
  return spawn(path, GUEST_ARENA_FD + 1, fd_map, &inherit, argv, envp);
}

int guest_port_receive(void* buf, size_t size, pid_t guest) {
  uint64_t wait_ns = 200000000ull;
  TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &wait_ns, NULL);
  struct _msg_info info;
  const int rcvid = MsgReceive(g_chid, buf, size, &info);
  if (rcvid > 0) {
    if (info.pid != guest) {
      MsgError(rcvid, EPERM);
      return 0;
    }
    g_rcvid = rcvid;
    /* An empty request is malformed, not "none". */
    return info.msglen > 0 ? info.msglen : 1;
  }
  if (rcvid == 0) {
    const struct _pulse* pulse = (const struct _pulse*)buf;
    if (pulse->code == _PULSE_CODE_DISCONNECT) ConnectDetach(pulse->scoid);
  } else if (errno != ETIMEDOUT && errno != EINTR) {
    printf("runner: MsgReceive failed: %s\n", strerror(errno));
    return -1;
  }
  return 0;
}

void guest_port_reply(const nbt_guest_rep* rep, const void* out, size_t len) {
  iov_t iov[2];
  SETIOV(&iov[0], rep, sizeof(*rep));
  SETIOV(&iov[1], out, len);
  MsgReplyv(g_rcvid, EOK, iov, len ? 2 : 1);
}

void guest_port_refuse(void) { MsgError(g_rcvid, EINVAL); }

void guest_port_close(void) {
  ChannelDestroy(g_chid);
  g_chid = -1;
}
