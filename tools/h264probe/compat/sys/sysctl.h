/* SPDX-License-Identifier: MPL-2.0 */
/* openh264 counts processors with sysctlbyname() outside Linux; QNX has no
 * sysctl: none found, it counts one (the probe sets its threads itself). */
#ifndef NBT_H264_COMPAT_SYS_SYSCTL_H
#define NBT_H264_COMPAT_SYS_SYSCTL_H
#include <stddef.h>
static inline int sysctlbyname(const char* name, void* old, size_t* oldlen, void* nw, size_t nwlen) {
  (void)name; (void)old; (void)oldlen; (void)nw; (void)nwlen;
  return -1;
}
#endif
