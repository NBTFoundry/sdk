/* SPDX-License-Identifier: MPL-2.0 */
/* Mode A: a module (ET_DYN, no imports, one export) loaded into the runner. */
#include <stdio.h>

#include "run.h"

void (*runner_module_mapped)(const char* path, const void* base, size_t size);

#ifdef __linux__
#include "module_elf.h"

/* The system's loader takes hard-float libraries alone, and ends the process
 * on another: a module is loaded here (module_elf.h). */
int runner_run_module(const char* path, int argc, char** argv, const nbt_host_v1* host) {
  nbt_module_image image;
  const char* why = NULL;
  if (nbt_module_load(path, NBT_MODULE_ENTRY_V1, &image, &why) != 0) {
    printf("runner: cannot load %s: %s\n", path, why ? why : "?");
    return RUNNER_CANNOT_START;
  }
  printf("runner: module loaded at %p\n", image.base);
  fflush(stdout);
  if (runner_module_mapped) runner_module_mapped(path, image.base, image.size);
  const int status = ((nbt_module_entry_v1)image.entry)(host, argc, argv);
  fflush(stdout);
  if (runner_module_mapped) runner_module_mapped(NULL, NULL, 0);
  nbt_module_unload(&image);
  return status;
}

#else
#include <dlfcn.h>

int runner_run_module(const char* path, int argc, char** argv, const nbt_host_v1* host) {
  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    printf("runner: cannot load %s: %s\n", path, dlerror());
    return RUNNER_CANNOT_START;
  }
  nbt_module_entry_v1 entry = (nbt_module_entry_v1)dlsym(lib, NBT_MODULE_ENTRY_V1);
  if (!entry) {
    printf("runner: no %s in %s\n", NBT_MODULE_ENTRY_V1, path);
    dlclose(lib);
    return RUNNER_NOT_RUNNABLE;
  }
  Dl_info info;
  if (dladdr((void*)entry, &info)) printf("runner: module loaded at %p\n", info.dli_fbase);
  fflush(stdout);
  const int status = entry(host, argc, argv);
  fflush(stdout);
  if (dlclose(lib) != 0) printf("runner: dlclose failed: %s\n", dlerror());
  return status;
}
#endif
