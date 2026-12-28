/* SPDX-License-Identifier: Apache-2.0 */
SECTIONS
{
	/* where Samsung's patch is, and not longer than that */
	. = 0x20003a00;
	.text : { *(.text*) *(.rodata*) }
	ASSERT(. <= 0x20003a00 + 2036, "the program is too long")
	/DISCARD/ : { *(.comment) *(.ARM*) *(.note*) }
}
