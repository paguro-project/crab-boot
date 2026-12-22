/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Layout of the image with the Qt front end (CRAB_QT, docs/QT.md). Same
 * conventions as linker.ld (PIE linked at 0, relocated by start.S, .bss
 * and the stack inside the file, 16 KiB padding), plus what the Qt side
 * needs: constructors, a TLS template. Everything is built without C++
 * exceptions, so there is no unwinder and no unwind tables.
 *
 * The data is split in two regions, which src/qt/runtime maps with
 * different memory types while Qt runs:
 *   - everything up to __wb_end (code, read-only data, the data of the Qt
 *     side: Qt, libc++, picolibc, the platform plugin and front end) is
 *     cacheable;
 *   - crab-boot's own data (its object files, crab-boot.dir) and its
 *     stack, __crab_data_start..__crab_data_end, stay non-cacheable: they
 *     hold DMA buffers and are shared with the MMU-off code.
 */

ENTRY(_start)

SECTIONS
{
	. = 0;
	_base = .;

	.text : {
		KEEP(*(.text.entry))
		*(.text .text.*)
	}

	.rodata : ALIGN(16) {
		*(.rodata .rodata.*)
	}

	/* Run by qtRuntimeCall the first time, MMU on. */
	.init_array : ALIGN(8) {
		__init_array_start = .;
		KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
		KEEP(*(.init_array .ctors))
		__init_array_end = .;
	}
	.fini_array : ALIGN(8) {
		KEEP(*(.fini_array .fini_array.* .dtors .dtors.*))
	}

	.data.rel.ro : ALIGN(16) {
		*(.data.rel.ro .data.rel.ro.*)
	}

	.got : ALIGN(8) {
		*(.got .got.plt)
	}

	.dynamic : ALIGN(8) { *(.dynamic) }
	.dynsym : ALIGN(8) { *(.dynsym) }
	.dynstr : { *(.dynstr) }
	.hash : ALIGN(8) { *(.hash) }
	.gnu.hash : ALIGN(8) { *(.gnu.hash) }

	.rela.dyn : ALIGN(8) {
		*(.rela.dyn .rela.*)
	}
	__rela_start = ADDR(.rela.dyn);
	__rela_end = ADDR(.rela.dyn) + SIZEOF(.rela.dyn);

	/* Packed relative relocations (--pack-dyn-relocs=relr), see start.S. */
	.relr.dyn : ALIGN(8) {
		*(.relr.dyn)
	}
	__relr_start = ADDR(.relr.dyn);
	__relr_end = ADDR(.relr.dyn) + SIZEOF(.relr.dyn);

	/* TLS template: copied into the block qtRuntime sets up. */
	.tdata : ALIGN(16) {
		__tdata_start = .;
		*(.tdata .tdata.*)
		__tdata_end = .;
	}
	.tbss : ALIGN(16) {
		*(.tbss .tbss.*)
	}
	__tbss_size = SIZEOF(.tbss);
	__tls_align = MAX(ALIGNOF(.tdata), ALIGNOF(.tbss));

	/* Data of the Qt side (everything not built in crab-boot.dir). */
	.libdata : ALIGN(64) {
		*(EXCLUDE_FILE(*crab-boot.dir/*) .data EXCLUDE_FILE(*crab-boot.dir/*) .data.*)
		*(EXCLUDE_FILE(*crab-boot.dir/*) .bss EXCLUDE_FILE(*crab-boot.dir/*) .bss.*)
		*(EXCLUDE_FILE(*crab-boot.dir/*) COMMON)
		QUAD(0)
		. = ALIGN(16384);
	}
	__wb_end = .;

	/* crab-boot's own data, .bss and stack, as in linker.ld. */
	.data : ALIGN(16384) {
		__crab_data_start = .;
		*(.data .data.*)

		. = ALIGN(16);
		__bss_start = .;
		*(.bss .bss.* COMMON)
		. = ALIGN(16);
		__bss_end = .;

		__stack_bottom = .;
		. += 0x10000;
		__stack_top = .;

		QUAD(0)
		. = ALIGN(16384);
		__crab_data_end = .;
	}

	.assets : ALIGN(16384) {
		KEEP(*(.assets .assets.*))
		KEEP(*(.qtmimedatabase))
		. = ALIGN(16384);
	}

	.payload : ALIGN(16384) {
		KEEP(*(.payload))
	}

	_end = .;

	/DISCARD/ : {
		/* No unwinder (no C++ exceptions): CFI from assembly is unused. */
		*(.eh_frame .eh_frame_hdr)
		*(.gcc_except_table .gcc_except_table.*)
		*(.comment)
		*(.note .note.*)
		*(.interp)
	}
}
