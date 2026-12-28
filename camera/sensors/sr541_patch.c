/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The program that goes into the SR541 camera sensor.
 *
 * The sensor has an ARM processor (ARMv6-M) of its own, with its program in
 * ROM: exposure, white balance, focus.  Some functions of that ROM are called
 * through pointers in memory, so that they can be replaced.  This file replaces
 * twelve of them.  It is written from what Samsung's patch does; the names are
 * our guesses.  See docs/camera-sensors.md, also for how it was checked.
 *
 * No C library, no division and no float here: the ROM has them.
 */

#include <stdint.h>

#define U8(a) (*(uint8_t *)(a))
#define S8(a) (*(int8_t *)(a))
#define U16(a) (*(uint16_t *)(a))
#define S16(a) (*(int16_t *)(a))
#define U32(a) (*(uint32_t *)(a))
#define CALL(a) (*(void (**)(void))(a))
/* registers of the chip */
#define R8(a) (*(volatile uint8_t *)(a))
#define R16(a) (*(volatile uint16_t *)(a))
#define R32(a) (*(volatile uint32_t *)(a))

/*
 * There is little room.  This keeps an address in a register, so that what is
 * near to it needs no address of its own.
 */
#define NEAR(name, address) \
	uint32_t name = (address); \
	__asm__("" : "+l" (name))

/* ---- in ROM ---- */

typedef uint32_t real;		/* the bits of a float */

#define ROM(type, address) ((type)(address))
#define rom_divide	ROM(uint64_t (*)(uint32_t, uint32_t), 0xdaf1)
#define rom_real	ROM(real (*)(uint32_t), 0xe7a1)
#define rom_scale	ROM(real (*)(real, int), 0xe7a9)	/* x * 2^n */
#define rom_quotient	ROM(real (*)(real, real), 0xe56d)
#define rom_product	ROM(real (*)(real, real), 0xea49)
#define rom_sum		ROM(real (*)(real, real), 0xe969)
#define rom_difference	ROM(real (*)(real, real), 0xeb51)
#define rom_whole	ROM(uint32_t (*)(real), 0xe719)
#define rom_frame_begin	ROM(void (*)(void), 0xc085)
#define rom_frame_end	ROM(void (*)(void), 0xc08f)
#define rom_apply	ROM(void (*)(uint32_t), 0xc705)
#define rom_measure	ROM(void (*)(void), 0x7fc5)
#define rom_brightness	ROM(void (*)(void), 0x3f4f)
#define rom_window	ROM(void (*)(void), 0x7353)
#define rom_focus_reset	ROM(void (*)(void), 0x7205)
#define rom_focus_begin	ROM(void (*)(void), 0x6fef)

#define HALF		0x3f000000u
#define ONE		0x3f800000u
#define THIRTY_TWO	0x42000000u
#define TWO_HUNDRED_56	0x43800000u

/* rom_divide() returns both */
#define QUOTIENT(x)	((uint32_t)(x))
#define REST(x)		((uint32_t)((x) >> 32))

/* ---- memory of the ROM's program ---- */

#define EXPOSURE	0x200002e0
#define FLICKER		0x20001270
#define FOCUS		0x200005b0
#define  FOCUS_FLAGS	(FOCUS + 0x24)
#define SEARCH		0x20002c00
#define  SEARCH_FLAGS	(SEARCH + 0x0a)
#define FOCUS_CALLS	0x20002c9c
#define GAIN		0x20001ba0
#define GAIN2		0x20001be0
#define GAIN3		0x20001c00
#define REALS		0x20001c38
#define GAIN_CALLS	0x20001cdc
#define WINDOWS		0x200007b0

/* ---- the chip ---- */

#define DIVIDER		0x40011000
#define COUNTERS	0x4000c800

/* the sensor starts here, at the beginning of the program */
__attribute__((used)) void start(void)
{
	/* the pointer from the start of the memory on, the function from here on */
#define REPLACE(pointer, function) \
	".hword " #pointer " - 0x20000000, " #function " - start\n"
	const uint16_t *call, *end;
	uint32_t memory = 0x20000000, here = (uint32_t)start;

	__asm__("adr %0, 1f\n"
		"b 2f\n"
		".balign 4\n"
		"1:\n"
		REPLACE(0x2000055c, weigh)
		REPLACE(0x20002d0c, focus_step)
		REPLACE(0x20002cc8, search_step)
		REPLACE(0x20002d00, each_frame)
		REPLACE(0x2000058c, flicker_step)
		REPLACE(0x20000578, brightness)
		REPLACE(0x20001c7c, read_gains)
		REPLACE(0x20001ce0, set_gains)
		REPLACE(0x20001c9c, share_gains)
		REPLACE(0x20002cac, window_begins)
		REPLACE(0x20002ca0, focus_reset)
		REPLACE(0x20002c9c, focus_begin)
		"2:\n" : "=l" (call));
	for (end = call + 24; call < end; call += 2)
		U32(memory + call[0]) = here + call[1];
}

static uint32_t swapped(uint32_t x)
{
	return (x << 8 | x >> 8) & 0xffff;
}

/* the nearest whole number */
static uint32_t rounded(real x)
{
	return (uint16_t)rom_whole(rom_sum(x, HALF));
}

/* the mean brightness of the picture's parts, each with its own weight */
static __attribute__((used)) void weigh(void)
{
	NEAR(m, 0x20000390);
	uint32_t row, column, rows = U8(0x200003b3), columns, count, mean, rest;
	int32_t change;

	U8(m + 0x03) = 0;
	U8(m + 0x02) = 0;
	for (row = 0; row < rows; U8(m + 0x02) = ++row) {
		U8(m + 0x03) = 0;
		columns = U8(0x200003b2);
		for (column = 0; column < columns; U8(m + 0x03) = ++column) {
			uint32_t weight = U8(0x20000448 + 8 * row + column / 2);

			weight = column & 1 ? weight & 15 : weight >> 4;
			U32(m + 0x10) += U8(0x20002110 + 16 * row + column) *
					   U8(m + 0x0f) * weight;
			U16(m + 0x14) += weight;
		}
	}

	NEAR(d, DIVIDER);
	NEAR(f, FLICKER);
	NEAR(x, EXPOSURE);
	NEAR(x2, EXPOSURE + 0x40);
	NEAR(b, 0x20000db0);

	count = U16(m + 0x14);
	R32(d + 0x08) = count;
	R32(d + 0x04) = U32(m + 0x10);
	mean = (uint8_t)R32(d + 0x0c);
	U8(x2 + 0x0a) = mean;
	rest = R32(d + 0x10);
	if (rest > count >> 1)
		U8(x2 + 0x0a) = ++mean;

	/* a change starts the search for flicker again */
	change = (uint8_t)mean - U8(x + 0x08);
	if (change < 0)
		change = -change;
	if (change > U8(x2 + 0x08))
		U16(f + 0x10) = 0;
	if (!REST(rom_divide(U32(0x20000094), U16(f + 0x14))))
		U16(f + 0x10) = 0;

	if (U8(0x20000302) & 1) {
		uint32_t now = U32(b + 0x0c);

		if (now >= U32(b + 0x20)) {
			U16(0x20000cc0) = U16(f + 0x16);
			U16(0x20000b0a) = U16(f + 0x18);
		} else if (now >= U32(b + 0x24)) {
			U16(0x20000cc0) = U16(f + 0x1a);
			U16(0x20000b0a) = U16(f + 0x1c);
		} else if (now >= U32(b + 0x28)) {
			U16(0x20000cc0) = U16(f + 0x1e);
			U16(0x20000b0a) = U16(0x20000436);
		}
	}
}

/* the next step of the focus */
static __attribute__((used)) void focus_step(void)
{
	NEAR(f, FOCUS);
	NEAR(g, FOCUS + 0x60);
	NEAR(h, FOCUS + 0xa0);
	NEAR(k, FOCUS + 0xd0);
	NEAR(c, FOCUS_CALLS);
	uint32_t state;

	if (!(U8(f) & 1) || !(U8(f) & 0x80) || !(U8(0x200000b8) & 0x80))
		return;
	if (REST(rom_divide(U8(k + 0x08), U8(k + 0x1b) + 1)))
		return;

	state = U8(f + 0x02);
	if (state == 1) {
		CALL(c + 0x14)();
	} else if (state == 3 || state == 4) {
		CALL(c + 0x1c)();
	} else if (state == 2 || state == 6) {
		if (U8(f + 0x03) == 3 && U8(f + 0x18) == S16(g + 0x16))
			U16(g + 0x16)--;
		CALL(c + 0x18)();
		if (U8(f + 0x03) == 1 && S8(f + 0x0a) > 12 &&
		    !U8(f + 0x0c)) {
			/* so that 100 times as much still fits */
			if (U32(g + 0x54) > 0x028f5c28)
				U32(g + 0x54) = 0x028f5c28;
			if (QUOTIENT(rom_divide(U32(g + 0x54) * 100,
						U32(g + 0x4c))) >
			    U8(h + 0x18)) {
				U16(f + 0x24) |= 0x0800;
				U8(f + 0x03) = 2;
			}
		}
	}
	if (S16(g + 0x16) < 0)
		U16(g + 0x16) = 0;
}

/* around each picture */
static __attribute__((used)) void each_frame(void)
{
	NEAR(f, FOCUS);
	NEAR(c, COUNTERS);
	rom_frame_begin();
	if (U8(f) & 1 && !(U16(f + 0x24) & 0x4000)) {
		R8(c + 0x05) |= 8;
		CALL(FOCUS_CALLS + 0x34)();
		R8(c + 0x05) &= ~8;
		rom_apply(U8(0x200001ea));
	}
	R32(0x4209099c) = U16(f + 0x24) & 1;
	if (U8(0x2000001c) & 0x10)
		rom_apply(U8(0x200001ea));
	R32(0x42190180) = 1;
	rom_frame_end();
}

/* while the lens moves through its range */
static __attribute__((used)) void search_step(void)
{
	NEAR(f, FOCUS);
	NEAR(g, FOCUS + 0x60);
	NEAR(s, SEARCH);
	NEAR(c, COUNTERS + 0x20);
	uint32_t at = U16(f + 0x12), end = U16(f + 0x16);
	uint32_t flags = U16(f + 0x24), state, i;

	if (!(U8(s + 0x0a) & 8)) {
		U8(s + 0x0a) |= 8;
		U16(f + 0x24) = flags & ~0x4000;
		U16(f + 0x12) = at - U8(f + 0x11);
		return;
	}

	if (at == end)
		U16(f + 0x24) = flags | 0x1002;
	else if (U8(f + 0x01) & 2 ? U16(g + 0x22) >= end :
				     U16(g + 0x24) == end)
		U16(f + 0x24) = flags | 0x2000;
	if (U16(f + 0x24) & 0x1000) {
		U8(f + 0x03) = 3;
		U16(g + 0x16) = 0;
		return;
	}

	if ((U8(f) >> 3 & 3) == 3) {
		uint32_t p = SEARCH;

		/* nothing may be zero: the ROM divides by it */
		for (i = 0; i < 5; i++, p += 4) {
			if (!U32(p + 0x4c)) {
				U32(p + 0x4c) = 1;
				U32(p + 0x60) = 1;
			}
			if (!U32(p + 0x24)) {
				U32(p + 0x24) = 1;
				U32(p + 0x38) = 1;
			}
		}
	}
	rom_measure();
	state = U8(f + 0x02);
	if (state != 2 && state != 6) {
		if (U8(s + 0x0a) & 8)
			U8(s + 0x0a) &= ~8;
		return;
	}

	/* found: go back a little and look closer */
	i = U8(f + 0x11);
	U16(f + 0x16) += i;
	U8(f + 0x1e) = state;
	U8(f + 0x11) = U8(s + 0x0d);
	flags = U16(f + 0x24) | 0x20;
	U16(f + 0x24) = flags;
	U16(g + 0x16) -= i + S8(f + 0x04);
	U8(f + 0x02) = 3;
	U8(f + 0x03) = 3;
	if (!(flags & 0x40))
		return;
	U16(0x20000686) = U16(f + 0x14);
	R16(c) = U16(g + 0x2a);
	R16(c + 0x28) = U16(g + 0x28);
	R16(c + 0x14) = U16(g + 0x2e);
	R16(c + 0x3c) = U16(g + 0x2c);
	if (U8(s + 0x0a) & 0x80) {
		R16(c + 0x18) = U16(WINDOWS + 0x12);
		U8(s + 0x0a) &= 0x7f;
	}
	U16(f + 0x24) = flags & ~0x40;
}

/* 50 or 60 Hz light: tries the other one after a while */
static __attribute__((used)) void flicker_step(void)
{
	NEAR(f, FLICKER);
	NEAR(x, EXPOSURE);
	uint32_t count = (uint16_t)(U16(f + 0x10) + 1), mode;

	U16(f + 0x10) = count;
	if (count <= U16(f + 0x12))
		return;
	U16(f + 0x10) = 0;
	mode = U8(x + 0x03) >> 6;
	if (U8(x + 0x05) == 0xff)
		U8(x) = (U8(x) & 0xf3) + (mode == 1 ? 8 : 4);
}

static __attribute__((used)) void brightness(void)
{
	NEAR(x, EXPOSURE);
	real gain, now;

	rom_brightness();
	if (U8(x + 0x06) != 8)
		return;
	gain = rom_scale(rom_real(U8(x + 0x12)), -5);
	now = rom_real(U32(x + 0x40));
	U32(x + 0x24) =
		rom_quotient(rom_quotient(rom_real(U32(x + 0x58)), now), gain);
}

/* gives the gains to the chip */
static __attribute__((used)) void set_gains(void)
{
	NEAR(g, GAIN);
	NEAR(r, REALS);
	if (U8(g + 0x01) & 2) {
		(*(void (**)(uint32_t))(GAIN_CALLS + 0x0c))(U32(r + 0x10));
		R8(0x40000204) = rom_whole(rom_sum(rom_difference(
			rom_quotient(TWO_HUNDRED_56, U32(r + 0x14)), THIRTY_TWO), HALF));
	}
	if (U8(GAIN + 0x41) & 4) {
		uint32_t digital = (uint16_t)rom_whole(rom_scale(U32(r + 0x18), 8));

		(*(void (**)(uint32_t, uint32_t))(GAIN_CALLS + 0x18))(
			U8(r + 0x04), digital);
	}
	U8(r + 0x0b) = 0;
}

/* 1/32 is the step of the analog gain */
static void use_gain(uint32_t steps)
{
	U8(GAIN3 + 0x14) = steps;
	U32(GAIN + 0x78) = rom_scale(rom_real(steps), -5);
}

static __attribute__((used)) void read_gains(void)
{
	NEAR(x, EXPOSURE);
	NEAR(g, GAIN);
	NEAR(h, GAIN3);
	uint32_t most = U8(x + 0x12), least = U8(x + 0x0e), lines, steps;
	real gain;

	U8(h + 0x15) = most;
	U8(h + 0x16) = least;
	U16(g + 0x32) = R16(0x40000342);
	lines = U32(x + 0x50);
	U32(g + 0x5c) = lines;
	gain = U32(h + 0x4c);
	if (!(gain << 1 >> 24))		/* zero, or nearly */
		gain = ONE;
	U32(g + 0x78) = gain;
	steps = rounded(rom_scale(gain, 5));
	U16(h + 0x28) = steps;
	if (steps > most)
		use_gain(most);
	else if (steps < least)
		use_gain(least);
	else
		U8(h + 0x14) = steps;
	U32(h + 0x54) = lines;
}

/* the exposure is at its end: the gains do the rest */
static __attribute__((used)) void share_gains(void)
{
	NEAR(g, GAIN);
	NEAR(h, GAIN2);
	NEAR(i, GAIN3 + 0x14);
	NEAR(x, EXPOSURE);
	uint32_t wanted, steps, least, digital, limit;
	real lines, gain;

	U8(h + 0x04) = 0;
	U8(0x20001bdf) = 0x80;
	if (U8(i) < U8(g + 0x1c) ||
	    U32(h + 0x74) != U32(x + 0x40))
		return;
	U8(h + 0x04) = 1;
	wanted = (U8(g + 0x13) << 8 | U8(g + 0x14)) * U16(g + 0x32);
	U32(g + 0x5c) = wanted;
	lines = rom_real(QUOTIENT(rom_divide(wanted, U32(x + 0x40))));
	U32(h + 0x44) = lines;
	gain = rom_real(U8(0x2000032a));
	gain = rom_quotient(rom_real(U8(x + 0x08)), gain);
	gain = rom_product(rom_product(U32(g + 0x78), U32(h + 0x70)), gain);
	gain = rom_quotient(gain, lines);
	if ((int32_t)gain > (int32_t)TWO_HUNDRED_56)
		gain = TWO_HUNDRED_56;
	U32(g + 0x78) = gain;

	steps = rounded(rom_scale(gain, 5));
	U16(i + 0x14) = steps;
	U8(i) = 0xff;
	if (U8(h + 0x06) < 0xff)
		use_gain(U8(h + 0x06));
	least = U8(h + 0x07);
	if (U8(i) < least)
		use_gain(least);

	if (U8(i) != steps) {
		gain = rom_real(U8(i));
		gain = rom_quotient(rom_real(steps), gain);
		U32(g + 0x7c) = gain;
		digital = (uint16_t)rom_whole(rom_scale(gain, 8));
		limit = swapped(U16(g + 0x22));
		if (digital > limit)
			digital = limit;
		limit = swapped(U16(g + 0x24));
		if (digital < limit)
			digital = limit;
		U16(h + 0x0a) = digital;
		U8(h + 0x01) |= 0x14;
	}
	U8(h + 0x01) |= 0x12;
}

static __attribute__((used)) void window_begins(void)
{
	NEAR(w, WINDOWS);
	NEAR(c, COUNTERS + 0x20);
	uint32_t height;

	rom_window();
	U16(FOCUS_FLAGS) |= 0x40;
	height = U16(w + 0x1a);
	if (R16(c + 0x18) < height) {
		U16(w + 0x12) = R16(c + 0x18);
		R16(c + 0x18) = height + 1;
		U8(SEARCH_FLAGS) |= 0x80;
	}
}

static __attribute__((used)) void focus_reset(void)
{
	rom_focus_reset();
	U16(FOCUS_FLAGS) &= 0xc021;
	U32(WINDOWS + 0x1c) = 0x200006c4;
}

static __attribute__((used)) void focus_begin(void)
{
	rom_focus_begin();
	U8(0x2000068a) = U8(FOCUS + 1) >> 2 & 3 ? 1 : 2;
}
