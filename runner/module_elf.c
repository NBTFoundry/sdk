/* SPDX-License-Identifier: MPL-2.0 */
#include "module_elf.h"

#ifdef __linux__
#include <elf.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum { kSegments = 16, kPage = 4096, kSpanMax = 256 << 20 };

struct image {
  uint8_t* base;
  uint32_t span;
  Elf32_Phdr ph[kSegments];
  unsigned segments;
};

static uint32_t page_down(uint32_t v) { return v & ~(uint32_t)(kPage - 1); }
static uint32_t page_up(uint32_t v) { return page_down(v + kPage - 1); }

/* [vaddr, vaddr + len) of the image, or NULL when it does not lie inside. */
static void* at(const struct image* m, uint32_t vaddr, uint32_t len) {
  return vaddr <= m->span && len <= m->span - vaddr ? m->base + vaddr : NULL;
}

static int read_whole(int fd, void* buf, size_t len, off_t offset) {
  size_t got = 0;
  while (got < len) {
    const ssize_t n = pread(fd, (uint8_t*)buf + got, len - got, offset + (off_t)got);
    if (n <= 0) return -1;
    got += (size_t)n;
  }
  return 0;
}

static const char* read_headers(int fd, struct image* m) {
  Elf32_Ehdr eh;
  if (read_whole(fd, &eh, sizeof(eh), 0) != 0) return "too short";
  if (memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 || eh.e_ident[EI_CLASS] != ELFCLASS32 ||
      eh.e_ident[EI_DATA] != ELFDATA2LSB || eh.e_type != ET_DYN || eh.e_machine != EM_ARM)
    return "not an ARM shared object";
  if (eh.e_phentsize != sizeof(Elf32_Phdr) || eh.e_phnum == 0 || eh.e_phnum > kSegments)
    return "bad program headers";
  m->segments = eh.e_phnum;
  if (read_whole(fd, m->ph, eh.e_phnum * sizeof(Elf32_Phdr), (off_t)eh.e_phoff) != 0) return "bad program headers";
  return NULL;
}

/* The loadable segments, in rising order and on pages of their own. */
static const char* map_segments(int fd, struct image* m) {
  uint32_t end = 0;
  for (unsigned i = 0; i < m->segments; ++i) {
    const Elf32_Phdr* p = &m->ph[i];
    if (p->p_type == PT_TLS || p->p_type == PT_INTERP) return "needs the system's loader";
    if (p->p_type != PT_LOAD) continue;
    if (p->p_filesz > p->p_memsz || p->p_vaddr >= kSpanMax || p->p_memsz > kSpanMax - p->p_vaddr ||
        page_down(p->p_vaddr) < end)
      return "bad segments";
    end = page_up(p->p_vaddr + p->p_memsz);
  }
  if (end == 0) return "nothing to load";
  void* base = mmap(NULL, end, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (base == MAP_FAILED) return "out of memory";
  m->base = (uint8_t*)base;
  m->span = end;
  for (unsigned i = 0; i < m->segments; ++i) {
    const Elf32_Phdr* p = &m->ph[i];
    if (p->p_type == PT_LOAD && read_whole(fd, m->base + p->p_vaddr, p->p_filesz, (off_t)p->p_offset) != 0)
      return "too short";
  }
  return NULL;
}

/* Relocates and finds `symbol`; every address comes from the file. */
static const char* link_image(const struct image* m, const char* symbol, void** entry) {
  uint32_t rel = 0, relsz = 0, symtab = 0, strtab = 0, strsz = 0, hash = 0;
  const Elf32_Phdr* dyn = NULL;
  for (unsigned i = 0; i < m->segments; ++i)
    if (m->ph[i].p_type == PT_DYNAMIC) dyn = &m->ph[i];
  const Elf32_Dyn* d = dyn ? (const Elf32_Dyn*)at(m, dyn->p_vaddr, dyn->p_memsz) : NULL;
  if (!d) return "no dynamic section";
  for (uint32_t i = 0; i < dyn->p_memsz / sizeof(*d) && d[i].d_tag != DT_NULL; ++i) {
    switch (d[i].d_tag) {
      case DT_REL: rel = d[i].d_un.d_ptr; break;
      case DT_RELSZ: relsz = d[i].d_un.d_val; break;
      case DT_SYMTAB: symtab = d[i].d_un.d_ptr; break;
      case DT_STRTAB: strtab = d[i].d_un.d_ptr; break;
      case DT_STRSZ: strsz = d[i].d_un.d_val; break;
      case DT_HASH: hash = d[i].d_un.d_ptr; break;
      case DT_NEEDED: case DT_RELA: case DT_JMPREL: case DT_TEXTREL: case DT_INIT: case DT_INIT_ARRAY:
        return "needs the system's loader";
      default: break;
    }
  }
  const Elf32_Rel* r = (const Elf32_Rel*)at(m, rel, relsz);
  if (relsz && !r) return "bad relocations";
  for (uint32_t i = 0; i < relsz / sizeof(*r); ++i) {
    uint8_t* where = (uint8_t*)at(m, r[i].r_offset, 4);
    if (!where || ELF32_R_TYPE(r[i].r_info) != R_ARM_RELATIVE) return "bad relocations";
    uint32_t v;
    memcpy(&v, where, 4);
    v += (uint32_t)(uintptr_t)m->base;
    memcpy(where, &v, 4);
  }
  const uint32_t* h = (const uint32_t*)at(m, hash, 8);
  const uint32_t count = h ? h[1] : 0;
  const Elf32_Sym* s = count <= 65536 ? (const Elf32_Sym*)at(m, symtab, count * (uint32_t)sizeof(*s)) : NULL;
  const char* names = (const char*)at(m, strtab, strsz);
  const size_t len = strlen(symbol) + 1;
  if (!s || !names) return "no symbols";
  for (uint32_t i = 1; i < count; ++i) {
    if (s[i].st_shndx == SHN_UNDEF) return "imports a symbol";
    if (s[i].st_name <= strsz && len <= strsz - s[i].st_name && memcmp(names + s[i].st_name, symbol, len) == 0) {
      *entry = at(m, s[i].st_value, 4);
      return *entry ? NULL : "bad entry point";
    }
  }
  return "no entry point";
}

static const char* protect(const struct image* m) {
  __builtin___clear_cache((char*)m->base, (char*)m->base + m->span);
  uint32_t end = 0;
  for (unsigned i = 0; i < m->segments; ++i) {
    const Elf32_Phdr* p = &m->ph[i];
    if (p->p_type != PT_LOAD) continue;
    const uint32_t from = page_down(p->p_vaddr), to = page_up(p->p_vaddr + p->p_memsz);
    const int prot = (p->p_flags & PF_R ? PROT_READ : 0) | (p->p_flags & PF_W ? PROT_WRITE : 0) |
                     (p->p_flags & PF_X ? PROT_EXEC : 0);
    if (from > end && mprotect(m->base + end, from - end, PROT_NONE) != 0) return "cannot protect it";
    if (to > from && mprotect(m->base + from, to - from, prot) != 0) return "cannot protect it";
    end = to;
  }
  for (unsigned i = 0; i < m->segments; ++i) {
    const Elf32_Phdr* p = &m->ph[i];
    if (p->p_type != PT_GNU_RELRO || !at(m, p->p_vaddr, p->p_memsz)) continue;
    const uint32_t from = page_down(p->p_vaddr), to = page_down(p->p_vaddr + p->p_memsz);
    if (to > from && mprotect(m->base + from, to - from, PROT_READ) != 0) return "cannot protect it";
  }
  return NULL;
}

int nbt_module_load(const char* path, const char* symbol, nbt_module_image* out, const char** why) {
  struct image m;
  memset(&m, 0, sizeof(m));
  memset(out, 0, sizeof(*out));
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  const char* error = fd < 0 ? "cannot open" : read_headers(fd, &m);
  if (!error) error = map_segments(fd, &m);
  if (fd >= 0) close(fd);
  if (!error) error = link_image(&m, symbol, &out->entry);
  if (!error) error = protect(&m);
  if (error) {
    if (m.base) munmap(m.base, m.span);
    if (why) *why = error;
    return -1;
  }
  out->base = m.base;
  out->size = m.span;
  return 0;
}

void nbt_module_unload(nbt_module_image* image) {
  if (image->base) munmap(image->base, image->size);
  memset(image, 0, sizeof(*image));
}
#endif
