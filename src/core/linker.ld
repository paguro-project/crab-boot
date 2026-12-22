/* SPDX-License-Identifier: GPL-2.0 */
/*
 * crab-boot is linked at 0 as a PIE and relocates itself (see start.S).
 *
 * The raw image handed to kmutil is produced with objcopy -O binary and
 * only covers PROGBITS data. iBoot reserves memory for the size of that
 * file, so .bss and the stack are folded into .data, and the build
 * passes --set-section-flags .data=contents to objcopy: they are emitted
 * as zeros and become part of the image instead of overlapping whatever
 * iBoot places after it. (lld keeps .data as NOBITS when it only holds
 * .bss input, even with a QUAD() at the end, hence the objcopy flag.)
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

	.data : ALIGN(16) {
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

		/*
		 * Pad the image to the 16 KiB page size. With an unaligned
		 * size (0x149a8 bytes) iBoot panicked while loading the
		 * boot object, before running a single instruction of ours.
		 */
		. = ALIGN(16384);
	}

	/*
	 * Large read-only pictures (boot logo, menu icons), placed after
	 * .data: code reaches them through the GOT (they are extern symbols
	 * of the generated files), so their distance from the code does not
	 * matter, while the statics in .data/.bss, reached with adr, stay
	 * within its +-1 MiB. Padded to 16 KiB like .data.
	 */
	.assets : ALIGN(16) {
		KEEP(*(.assets .assets.*))
		. = ALIGN(16384);
	}

	/*
	 * Optional size test payload (CRAB_TEST_PAYLOAD_MB). After everything
	 * else so code and data stay within the +-1 MiB reach of
	 * -mcmodel=tiny. Padded to 16 KiB, so the image stays 16 KiB aligned.
	 */
	.payload : ALIGN(16384) {
		KEEP(*(.payload))
	}

	_end = .;

	/DISCARD/ : {
		*(.comment)
		*(.note .note.*)
		*(.eh_frame .eh_frame_hdr)
		*(.interp)
	}
}
