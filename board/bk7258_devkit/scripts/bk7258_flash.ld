/* SPDX-License-Identifier: Apache-2.0 */

OUTPUT_FORMAT("elf32-littlearm", "elf32-bigarm", "elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(__start)

/* g_bk7258_boot_vectors and _vectors (bk7258_vectors.c) are matched into
 * the .bk_boot_vectors / .ram_vectors output sections below purely by
 * input section name.  Nothing in the C code references either symbol
 * directly, so without this EXTERN() the linker never has a reason to
 * pull bk7258_vectors.o out of libarch.a in the first place: KEEP() only
 * protects sections that are already part of the link from
 * --gc-sections, it does not force extraction of an otherwise-unused
 * static archive member.  Without this, both output sections silently
 * come out empty (verified via nuttx.map) and the boot/runtime vector
 * tables are missing at runtime, not just failing the size ASSERT below.
 */
EXTERN(g_bk7258_boot_vectors)
EXTERN(g_bk7258_cpu1_vectors)
EXTERN(_vectors)

MEMORY
{
  /* The flash holds CRC-encoded data, so a partition's XIP base is its encoded
   * address scaled by 32/34: application1 sits at encoded 0x2db000, which is
   * payload 0x2b0000, and the CP bootrom resets CPU1 to exactly 0x022b0000. */
  FLASH (rx)  : ORIGIN = 0x022b0000, LENGTH = 0x00160000

  /* CPU0 already owns SRAM well past 0x28058000: its own vector table starts
   * with SP=0x2803c800 and its heap and media buffers reach up past 0x2804f000,
   * while CPU1's factory image points its stack at 0x28090000.  The AP window
   * therefore starts at 0x28058000, not at the 0x28010000 the stock layout
   * suggests; sharing from 0x28010000 corrupts CP and stalls the boot. */
  RAM   (rwx) : ORIGIN = 0x28058000, LENGTH = 0x0001B800
  SWAP  (rw)  : ORIGIN = 0x2809f800, LENGTH = 0x00000800
  PSRAM_SECTION (rw) : ORIGIN = 0x60a00000, LENGTH = 0x00600000
}

__ap_ram_start = ORIGIN(RAM);
__ap_ram_end = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
  .bk_boot_vectors ORIGIN(FLASH) : ALIGN(512)
  {
    KEEP(*(.bk_boot_vectors))
  } > FLASH

  /* BK7258 CPU1 loader expects its second vector table at AP image offset
   * 0x200, matching the vendor app1.bin layout. */
  .bk_cpu1_vectors ORIGIN(FLASH) + 0x200 : ALIGN(512)
  {
    KEEP(*(.bk_cpu1_vectors))
  } > FLASH

  .gnu.sgstubs : ALIGN(32)
  {
    KEEP(*(.gnu.sgstubs*))
  } > FLASH

  .text : ALIGN(4)
  {
    _stext = .;
    KEEP(*(.start_text))
    *(.text .text.*)
    *(.rodata .rodata.*)
    KEEP(*(.init))
    KEEP(*(.fini))
    _etext = .;
  } > FLASH

  .init_array : ALIGN(4)
  {
    _sinit = ABSOLUTE(.);
    __init_array_start = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    __init_array_end = .;
    _einit = ABSOLUTE(.);
  } > FLASH

  .ARM.extab : ALIGN(4)
  {
    *(.ARM.extab* .gnu.linkonce.armextab.*)
  } > FLASH

  __exidx_start = .;
  .ARM.exidx : ALIGN(4)
  {
    *(.ARM.exidx* .gnu.linkonce.armexidx.*)
  } > FLASH
  __exidx_end = .;

  .data : ALIGN(8)
  {
    _sdata = .;
    *(.data .data.* .sdata .sdata.*)
    _edata = .;
  } > RAM AT > FLASH
  _eronly = LOADADDR(.data);

  .ram_vectors : ALIGN(512)
  {
    __ram_vectors_start = .;
    KEEP(*(.ram_vectors))
    __ram_vectors_end = .;
  } > RAM AT > FLASH
  __ram_vectors_load = LOADADDR(.ram_vectors);

  .bss (NOLOAD) : ALIGN(8)
  {
    _sbss = .;
    *(.bss .bss.* .sbss .sbss.*)
    *(COMMON)
    _ebss = .;
  } > RAM

  .noinit (NOLOAD) : ALIGN(8)
  {
    *(.noinit .noinit.*)
  } > RAM

  /* CPU1 stays in a WFI loop until an SMP port exists, but its vector table
   * still needs a stack pointer, so keep a small dedicated stack apart from
   * the idle thread's.  It must come before .idle_stack: __heap_start is
   * derived from the end of .idle_stack, so anything placed after it would be
   * overlapped by the heap. */
  .cpu1_stack (NOLOAD) : ALIGN(8)
  {
    __cpu1_stack_base = .;
    . += 0x400;
    __cpu1_stack_top = .;
  } > RAM

  .idle_stack (NOLOAD) : ALIGN(8)
  {
    __idle_stack_base = .;
    . += 0x1000;
    __idle_stack_top = .;
  } > RAM

  .swap (NOLOAD) : ALIGN(32)
  {
    __swap_start = .;
    KEEP(*(.swap .swap.*))
    __swap_end = ORIGIN(SWAP) + LENGTH(SWAP);
  } > SWAP

  .psram.data : ALIGN(8)
  {
    __ap_psram_data_start = .;
    *(.psram.data .psram.data.*)
    __ap_psram_data_end = .;
  } > PSRAM_SECTION AT > FLASH

  .psram.bss (NOLOAD) : ALIGN(8)
  {
    __ap_psram_bss_start = .;
    *(.psram.bss .psram.bss.*)
    __ap_psram_bss_end = .;
  } > PSRAM_SECTION

  .psram.noinit (NOLOAD) : ALIGN(8)
  {
    __ap_psram_noinit_start = .;
    *(.psram.noinit .psram.noinit.*)
    __ap_psram_noinit_end = .;
  } > PSRAM_SECTION

  __ap_psram_section_start = ORIGIN(PSRAM_SECTION);
  __ap_psram_section_end = ORIGIN(PSRAM_SECTION) + LENGTH(PSRAM_SECTION);

  __heap_start = ALIGN(ADDR(.idle_stack) + SIZEOF(.idle_stack), 8);
  __heap_end = __ap_ram_end;
  _eram = __ap_ram_end;

  /DISCARD/ :
  {
    *(.note .note.*)
    *(.comment)
  }

  ASSERT(ADDR(.bk_boot_vectors) == ORIGIN(FLASH),
         "AP boot vector is not at image offset zero")
  ASSERT((ADDR(.bk_boot_vectors) & 0x1ff) == 0,
         "AP boot vector is not 512-byte aligned")
  ASSERT((ADDR(.ram_vectors) & 0x1ff) == 0,
         "AP runtime vector is not 512-byte aligned")
  ASSERT(SIZEOF(.bk_boot_vectors) >= 0x108,
         "AP boot vector does not contain BK legacy magic")
  ASSERT(_ebss <= __ap_ram_end, "AP bss overlaps CP RAM")
  ASSERT(__heap_start < __heap_end, "AP heap is empty")
  ASSERT(__heap_end <= __ap_ram_end, "AP heap overlaps CP RAM")
  ASSERT(ORIGIN(SWAP) == 0x2809f800, "app_ab SWAP base mismatch")
  ASSERT(LENGTH(SWAP) == 0x00000800, "app_ab SWAP size mismatch")
  ASSERT(ADDR(.swap) == ORIGIN(SWAP), "SWAP section base mismatch")
  ASSERT(SIZEOF(.swap) == 0, "AP must not allocate objects in shared SWAP")
  ASSERT(__heap_end <= ORIGIN(SWAP), "AP heap overlaps shared SWAP")
  ASSERT(ORIGIN(PSRAM_SECTION) == 0x60a00000,
         "AP PSRAM section base mismatch")
  ASSERT(LENGTH(PSRAM_SECTION) == 0x00600000,
         "AP PSRAM section size mismatch")
  ASSERT(__ap_psram_section_end == 0x61000000,
         "16 MB PSRAM layout end mismatch")
  ASSERT(SIZEOF(.psram.data) == 0,
         ".psram.data requires reset-stage copy support")
  ASSERT(SIZEOF(.psram.bss) == 0,
         ".psram.bss requires reset-stage clear support")
  ASSERT(SIZEOF(.psram.noinit) == 0,
         ".psram.noinit is not enabled for the initial PSRAM port")
}
