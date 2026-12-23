/* SPDX-License-Identifier: MPL-2.0 */
/* Loads a module (docs/native-apps.md: ET_DYN, ARM, no imports, relative
 * relocations only) into this process without the system's loader: on Linux
 * that one refuses modules, whose calls are softfp. The file's code is copied
 * into memory, so it may lie on a partition mounted noexec. */
#ifndef NBT_RUNNER_MODULE_ELF_H
#define NBT_RUNNER_MODULE_ELF_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nbt_module_image {
  void* base; /* where address 0 of the file lies */
  size_t size;
  void* entry; /* the symbol asked for */
} nbt_module_image;

/* 0, or -1 with `why` set and nothing left mapped. */
int nbt_module_load(const char* path, const char* symbol, nbt_module_image* out, const char** why);
void nbt_module_unload(nbt_module_image* image);

#ifdef __cplusplus
}
#endif

#endif
