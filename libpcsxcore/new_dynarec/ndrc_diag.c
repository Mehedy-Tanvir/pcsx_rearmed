/*
 * PS1 Emulator for Android
 * Copyright (C) 2024-2026 MST. ROKIEA SULTANA
 * 2 No. College Gate Bylane, Mymensingh - 2207, Bangladesh (BD)
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 only.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

/* Translation-cache diagnostics, see ndrc_diag.h for the design notes.
 *
 * Cost model:
 *   - compile time: one store per 256 bytes of generated code
 *   - runtime:       nothing whatsoever
 *   - fault time:    a handful of stores + one indexed load
 */

#include <string.h>

#include "ndrc_diag.h"
#include "../r3000a.h"

#define MAP_MASK ((1u << NDRC_DIAG_MAP_SHIFT) - 1u)

/* Host pc -> guest address map. Indexed by (host - tc_base) >> SHIFT.
 * 0 means "unknown"; no real block starts at guest address 0. */
static uint32_t ndrc_diag_map[NDRC_DIAG_MAP_SIZE];

/* Written once from new_dynarec_init(), before the emulation thread exists. */
static volatile uintptr_t ndrc_diag_tc_base;
static volatile size_t    ndrc_diag_tc_size;

/* Fault ring. Single writer (the faulting thread), read from normal context. */
static volatile uint32_t        ndrc_diag_fault_seq;
static struct ndrc_fault_info   ndrc_diag_faults[NDRC_DIAG_FAULT_SLOTS];

void ndrc_diag_reset(void)
{
	memset(ndrc_diag_map, 0, sizeof(ndrc_diag_map));
	memset(ndrc_diag_faults, 0, sizeof(ndrc_diag_faults));
	ndrc_diag_fault_seq = 0;
}

void ndrc_diag_set_tc_range(void *base, size_t size)
{
	ndrc_diag_tc_base = (uintptr_t)base;
	ndrc_diag_tc_size = base ? size : 0;
}

int ndrc_diag_get_tc_range(void **base, size_t *size)
{
	uintptr_t b = ndrc_diag_tc_base;

	if (b == 0)
		return 0;
	if (base)
		*base = (void *)b;
	if (size)
		*size = ndrc_diag_tc_size;
	return 1;
}

void ndrc_diag_record_block(uint32_t tc_offset, uint32_t tc_length,
	uint32_t vaddr)
{
	uint32_t first, last, idx, chunk_off;

	if (tc_length == 0 || vaddr == 0)
		return;

	first = tc_offset >> NDRC_DIAG_MAP_SHIFT;
	last = (tc_offset + tc_length - 1u) >> NDRC_DIAG_MAP_SHIFT;
	if (first >= NDRC_DIAG_MAP_SIZE)
		return;
	if (last >= NDRC_DIAG_MAP_SIZE)
		last = NDRC_DIAG_MAP_SIZE - 1u;

	chunk_off = first << NDRC_DIAG_MAP_SHIFT;
	for (idx = first; idx <= last; idx++) {
		uint32_t delta = chunk_off > tc_offset ? chunk_off - tc_offset : 0;
		/* Last writer wins: adjacent blocks that share a 256-byte chunk
		 * only blur the address by less than one chunk. */
		ndrc_diag_map[idx] = vaddr + delta;
		chunk_off += 1u << NDRC_DIAG_MAP_SHIFT;
	}
}

uint32_t ndrc_diag_resolve(uint32_t tc_offset)
{
	uint32_t idx, base;

	if (tc_offset == NDRC_DIAG_NO_ADDR)
		return NDRC_DIAG_NO_ADDR;

	idx = tc_offset >> NDRC_DIAG_MAP_SHIFT;
	if (idx >= NDRC_DIAG_MAP_SIZE)
		return NDRC_DIAG_NO_ADDR;

	base = ndrc_diag_map[idx];
	if (base == 0)
		return NDRC_DIAG_NO_ADDR;

	return base + (tc_offset & MAP_MASK);
}

/* Async-signal-safe. Do not add anything here that can allocate, lock, log or
 * call into the C++ runtime. */
void ndrc_diag_capture_fault(int sig, int code, uintptr_t pc,
	uintptr_t fault_addr)
{
	uint32_t seq = ndrc_diag_fault_seq + 1u;
	struct ndrc_fault_info *f = &ndrc_diag_faults[seq % NDRC_DIAG_FAULT_SLOTS];
	uintptr_t base = ndrc_diag_tc_base;
	size_t size = ndrc_diag_tc_size;
	uint32_t off;

	f->signal = (uint32_t)sig;
	f->si_code = (int32_t)code;
	f->pc = pc;
	f->fault_addr = fault_addr;

	if (base != 0 && pc >= base && pc < base + size) {
		off = (uint32_t)(pc - base);
		f->in_tc = 1;
		f->tc_offset = off;
		f->block_vaddr = ndrc_diag_resolve(off);
	} else {
		f->in_tc = 0;
		f->tc_offset = NDRC_DIAG_NO_ADDR;
		f->block_vaddr = NDRC_DIAG_NO_ADDR;
	}

	/* psxRegs is plain memory; torn values are possible and acceptable. */
	f->guest_pc = (uint32_t)psxRegs.pc;
	f->cycle = (uint32_t)psxRegs.cycle;

	f->seq = seq;
	ndrc_diag_fault_seq = seq;
}

int ndrc_diag_peek_fault(struct ndrc_fault_info *out)
{
	uint32_t seq = ndrc_diag_fault_seq;

	if (seq == 0 || out == NULL)
		return 0;
	*out = ndrc_diag_faults[seq % NDRC_DIAG_FAULT_SLOTS];
	return 1;
}

uint32_t ndrc_diag_fault_count(void)
{
	return ndrc_diag_fault_seq;
}
