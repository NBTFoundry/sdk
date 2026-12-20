/* SPDX-License-Identifier: MPL-2.0 */
/* For LLD, the NBT toolchain's linker, on top of its built-in layout:
 * constructors and destructors go to private sections that
 * module/runtime/crt.c runs, so the QNX loader sees no DT_INIT_ARRAY or
 * DT_FINI_ARRAY to run on its own. OVERWRITE_SECTIONS places them where LLD
 * puts any section of their type, with the RELRO data; no anchor needed. */
OVERWRITE_SECTIONS
{
  .nbt_preinit_array : {
    PROVIDE_HIDDEN(__nbt_preinit_array_start = .);
    KEEP(*(.preinit_array))
    PROVIDE_HIDDEN(__nbt_preinit_array_end = .);
  }
  .nbt_init_array : {
    PROVIDE_HIDDEN(__nbt_init_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    PROVIDE_HIDDEN(__nbt_init_array_end = .);
  }
  .nbt_fini_array : {
    PROVIDE_HIDDEN(__nbt_fini_array_start = .);
    KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
    KEEP(*(.fini_array))
    /* picolibc's atexit/__cxa_atexit runner (C++ static destructors). Last
     * here, so it runs first: the array runs backwards. */
    KEEP(*(.fini_array_onexit))
    PROVIDE_HIDDEN(__nbt_fini_array_end = .);
  }
}
/* x86 payloads unwind through .eh_frame (DWARF): the toolchain's libunwind
 * finds the payload's own tables here. Unused on ARM (EHABI tables, found
 * through __exidx_start and __exidx_end), where nothing refers to them. */
PROVIDE_HIDDEN(__eh_frame_start = ADDR(.eh_frame));
PROVIDE_HIDDEN(__eh_frame_end = ADDR(.eh_frame) + SIZEOF(.eh_frame));
PROVIDE_HIDDEN(__eh_frame_hdr_start = ADDR(.eh_frame_hdr));
PROVIDE_HIDDEN(__eh_frame_hdr_end = ADDR(.eh_frame_hdr) + SIZEOF(.eh_frame_hdr));
