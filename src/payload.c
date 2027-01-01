/* SPDX-License-Identifier: MPL-2.0 */
#include "nbt/app/payload.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { kMaxPayload = 64 << 20, kNoteName = 0x0054424e /* "NBT\0" */ };

/* The runner loads payloads built for its own CPU: x86 (EM_386) on the
 * original NBT, ARM (EM_ARM) on NBT Evo and everywhere else. */
#if defined(__i386__) || defined(__X86__)
enum { kMachine = 3 };
#define NBT_PAYLOAD_NOT_MACHINE "not x86"
#else
enum { kMachine = 40 };
#define NBT_PAYLOAD_NOT_MACHINE "not ARM"
#endif

static uint16_t rd16(const uint8_t* p) {
  return (uint16_t)(p[0] | p[1] << 8);
}
static uint32_t rd32(const uint8_t* p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int fail(const char** why, const char* text) {
  if (why) *why = text;
  return -1;
}

/* ELF32 little-endian for this CPU only; every offset is checked against the size. */
int nbt_payload_parse(const uint8_t* d, size_t size, nbt_payload_info* out, const char** why) {
  if (size < 52 || memcmp(d, "\177ELF", 4) != 0) return fail(why, "not an ELF file");
  if (d[4] != 1 || d[5] != 1) return fail(why, "not 32-bit little-endian ELF");
  const uint16_t type = rd16(d + 16), machine = rd16(d + 18);
  if (machine != kMachine) return fail(why, NBT_PAYLOAD_NOT_MACHINE);
  const uint32_t phoff = rd32(d + 28);
  const uint16_t phentsize = rd16(d + 42), phnum = rd16(d + 44);
  if (phentsize < 32 || phnum == 0 || phnum > 64 || phoff > size ||
      (size_t)phnum * phentsize > size - phoff)
    return fail(why, "bad program headers");
  int found = 0;
  uint32_t systems = 0;
  for (uint16_t i = 0; i < phnum; ++i) {
    const uint8_t* ph = d + phoff + (size_t)i * phentsize;
    if (rd32(ph) != 4 /* PT_NOTE */) continue;
    const uint32_t off = rd32(ph + 4), len = rd32(ph + 16);
    if (off > size || len > size - off) return fail(why, "bad note segment");
    uint32_t pos = 0;
    while (len - pos >= 12) {
      const uint8_t* n = d + off + pos;
      const uint32_t namesz = rd32(n), descsz = rd32(n + 4), ntype = rd32(n + 8);
      const uint32_t name_room = (namesz + 3u) & ~3u, desc_room = (descsz + 3u) & ~3u;
      if (namesz > 64 || descsz > 1024 || name_room + desc_room > len - pos - 12) break;
      const uint8_t* desc = n + 12 + name_room;
      if (namesz == 4 && rd32(n + 12) == kNoteName) {
        if (ntype == 1 && descsz >= 12 && !found) {
          found = 1;
          out->abi_major = rd32(desc);
          out->abi_minor = rd32(desc + 4);
          out->mode = rd32(desc + 8);
        } else if (ntype == 2 && descsz >= 4) {
          systems = rd32(desc);
        }
      }
      pos += 12 + name_room + desc_room;
    }
  }
  if (found) {
    if (out->mode == NBT_PAYLOAD_MODULE && type != 3 /* ET_DYN */)
      return fail(why, "module is not ET_DYN");
    if (out->mode == NBT_PAYLOAD_GUEST && type != 2 /* ET_EXEC */)
      return fail(why, "guest is not ET_EXEC");
    if (out->mode != NBT_PAYLOAD_MODULE && out->mode != NBT_PAYLOAD_GUEST)
      return fail(why, "unknown mode");
    out->systems = out->mode == NBT_PAYLOAD_MODULE ? (uint32_t)(NBT_SYSTEM_QNX | NBT_SYSTEM_LINUX)
                   : systems                       ? systems
                                                   : (uint32_t)NBT_SYSTEM_QNX;
    return 0;
  }
  return fail(why, "no NBT ABI note");
}

int nbt_payload_read(const char* path, nbt_payload_info* out, const char** why) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) return fail(why, "cannot open");
  struct stat st;
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 52 || st.st_size > kMaxPayload) {
    close(fd);
    return fail(why, "not a regular file of a sane size");
  }
  /* Notes sit near the start: read the headers and the first 64 KiB. */
  size_t want = st.st_size < 65536 ? (size_t)st.st_size : 65536;
  uint8_t* buf = (uint8_t*)malloc(want);
  if (!buf) {
    close(fd);
    return fail(why, "out of memory");
  }
  size_t got = 0;
  while (got < want) {
    ssize_t n = read(fd, buf + got, want - got);
    if (n <= 0) break;
    got += (size_t)n;
  }
  close(fd);
  int rc = nbt_payload_parse(buf, got, out, why);
  free(buf);
  return rc;
}

/* Whether `path` is this payload already: our own plain file, 0700, with the same bytes. */
static int same_payload(const char* path, int exe, off_t start, uint32_t size) {
  struct stat st;
  if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0; /* a link is replaced */
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return 0;
  int same = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
             st.st_uid == geteuid() && (st.st_mode & 07777) == 0700 && st.st_size == (off_t)size &&
             lseek(exe, start, SEEK_SET) == start;
  uint8_t have[8192], want[8192];
  while (same && size > 0) {
    const size_t part = size < sizeof(want) ? size : sizeof(want);
    same = read(exe, want, part) == (ssize_t)part && read(fd, have, part) == (ssize_t)part &&
           memcmp(have, want, part) == 0;
    size -= (uint32_t)part;
  }
  close(fd);
  return same;
}

int nbt_payload_extract(const char* exe, const char* out_path, const char** why) {
  int fd = open(exe, O_RDONLY);
  if (fd < 0) return fail(why, "cannot open the executable");
  struct stat st;
  uint8_t trailer[NBT_PAYLOAD_TRAILER_SIZE];
  if (fstat(fd, &st) != 0 || st.st_size < NBT_PAYLOAD_TRAILER_SIZE ||
      lseek(fd, st.st_size - NBT_PAYLOAD_TRAILER_SIZE, SEEK_SET) < 0 ||
      read(fd, trailer, sizeof(trailer)) != (ssize_t)sizeof(trailer)) {
    close(fd);
    return fail(why, "cannot read the executable");
  }
  if (memcmp(trailer, NBT_PAYLOAD_TRAILER_MAGIC, 8) != 0) {
    close(fd);
    return 0;
  }
  const uint32_t lo = rd32(trailer + 8), hi = rd32(trailer + 12);
  if (hi != 0 || lo == 0 || lo > (uint32_t)kMaxPayload ||
      (off_t)lo > st.st_size - NBT_PAYLOAD_TRAILER_SIZE) {
    close(fd);
    return fail(why, "bad payload trailer");
  }
  const off_t start = st.st_size - NBT_PAYLOAD_TRAILER_SIZE - (off_t)lo;
  /* An earlier start's copy, unchanged, is kept: a slow or full disk then costs nothing. */
  if (same_payload(out_path, fd, start, lo)) {
    close(fd);
    return 1;
  }
  /* Written beside an older copy, which stays until the new one is whole. In place where there is
   * no rename (/dev/shmem). */
  char next[PATH_MAX];
  const int in_place = strncmp(out_path, "/dev/shmem/", 11) == 0;
  if (snprintf(next, sizeof(next), "%s%s", out_path, in_place ? "" : ".new") >= (int)sizeof(next)) {
    close(fd);
    return fail(why, "the payload's path is too long");
  }
  unlink(next);
  const int out = open(next, O_WRONLY | O_CREAT | O_EXCL, 0700);
  if (out < 0) {
    close(fd);
    return fail(why, "cannot create the payload file");
  }
  uint8_t buf[16384];
  uint32_t left = lseek(fd, start, SEEK_SET) == start ? lo : 0;
  const int placed = left != 0;
  while (left > 0) {
    ssize_t n = read(fd, buf, left < sizeof(buf) ? left : sizeof(buf));
    if (n <= 0 || write(out, buf, (size_t)n) != n) break;
    left -= (uint32_t)n;
  }
  close(fd);
  if (close(out) != 0 || !placed || left != 0 || (!in_place && rename(next, out_path) != 0)) {
    unlink(next);
    return fail(why, "cannot write the payload");
  }
  return 1;
}
