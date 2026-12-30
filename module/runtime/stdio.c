/* SPDX-License-Identifier: MPL-2.0 */
/* fflush for modules and guests: fflush(NULL) flushes the standard streams.
 * picolibc's reads through the null pointer instead, a crash where the C
 * standard asks for every open output stream (an application that flushes
 * all, then ends with _exit while a thread is still busy). picolibc keeps no
 * list of its streams: files opened with fopen are not flushed by
 * fflush(NULL), as they are not when the program ends without fclose. */
#include <stdio.h>

static int flush_stream(FILE* stream) {
  return stream->flush ? stream->flush(stream) : 0;
}

int fflush(FILE* stream) {
  if (stream) return flush_stream(stream);
  const int out = flush_stream(stdout);
  const int err = flush_stream(stderr);
  return out || err ? EOF : 0;
}
