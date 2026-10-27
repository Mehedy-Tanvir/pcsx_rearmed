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

/*
 * Translation-cache diagnostics (ndrc_diag).
 *
 * The ari64 dynarec keeps its generated code in an executable buffer inside
 * the library's .bss, so an ARM64 fault there is reported by the platform as
 * "[anon:.bss] + 0x389a78". That host address is useless on its own: it does
 * not say which guest (MIPS) address was being executed.
 *
 * This module keeps a coarse host->guest map of the code cache:
 *
 *   map[(pc - tc_base) >> NDRC_DIAG_MAP_SHIFT] = guest vaddr
 *
 * Entries are written by block_info_finish(), i.e. only when a *new* block is
 * translated (thousands of times per session), never per frame. Lookup is a
 * single indexed load, so it is usable from inside a signal handler.
 *
 * Everything here is async-signal-safe: no allocation, no locks, no logging,
 * no libc calls that can take a lock. ndrc_diag_capture_fault() only performs
 * plain stores into pre-faulted static memory.
 */

#ifndef NDRC_DIAG_H
#define NDRC_DIAG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Granularity of the host->guest map: 256 bytes gives +/-64 instructions of
 * accuracy, which is plenty to identify the offending block, and costs 256 KiB
 * of zero-filled .bss. */
#define NDRC_DIAG_MAP_SHIFT 8
#define NDRC_DIAG_MAP_BYTES (16u * 1024u * 1024u)
#define NDRC_DIAG_MAP_SIZE  (NDRC_DIAG_MAP_BYTES >> NDRC_DIAG_MAP_SHIFT)

/* "no address" marker used in the map and in fault records */
#define NDRC_DIAG_NO_ADDR 0xffffffffu

/* How many faults are remembered (the recovery layer only allows a couple of
 * recoveries, but keeping a few extras makes logcat useful even when the
 * process is about to die). */
#define NDRC_DIAG_FAULT_SLOTS 4

struct ndrc_fault_info {
	uint32_t seq;        /* 1-based fault counter */
	uint32_t signal;     /* SIGSEGV / SIGBUS */
	int32_t si_code;     /* SEGV_MAPERR, SEGV_ACCERR, BUS_ADRALN, ... */
	uint32_t in_tc;      /* pc was inside the translation cache / trampolines */
	uintptr_t pc;        /* host pc at fault time */
	uintptr_t fault_addr; /* si_addr */
	uint32_t tc_offset;  /* pc - translation cache base, NO_ADDR if not mapped */
	uint32_t guest_pc;   /* psxRegs.pc at fault time */
	uint32_t cycle;      /* psxRegs.cycle at fault time */
	uint32_t block_vaddr; /* guest address of the block containing pc */
};

/* Forget all state (map, counters, fault slots). Called on every code-cache
 * clear; a full rebuild follows, so old entries would only mislead. */
void ndrc_diag_reset(void);

/* Publish the translation cache address range. Called from
 * new_dynarec_init(); the range covers the code cache *and* the far-call
 * trampoline table that lives directly after it in the same allocation. */
void ndrc_diag_set_tc_range(void *base, size_t size);
int ndrc_diag_get_tc_range(void **base, size_t *size);

/* Record that [tc_offset, tc_offset + tc_length) holds generated code for the
 * guest block starting at vaddr. Compile-time only. */
void ndrc_diag_record_block(uint32_t tc_offset, uint32_t tc_length,
	uint32_t vaddr);

/* Translate a host tc offset back to the guest address of its block.
 * Returns NDRC_DIAG_NO_ADDR when unknown. Safe from a signal handler. */
uint32_t ndrc_diag_resolve(uint32_t tc_offset);

/* Capture a fault. MUST be async-signal-safe: stores only. */
void ndrc_diag_capture_fault(int sig, int code, uintptr_t pc,
	uintptr_t fault_addr);

/* Copy the most recent fault record out. Returns 1 on success. Normal
 * (non-signal) context only. */
int ndrc_diag_peek_fault(struct ndrc_fault_info *out);

/* Total number of captured faults since the last reset. */
uint32_t ndrc_diag_fault_count(void);

#ifdef __cplusplus
}
#endif

#endif /* NDRC_DIAG_H */
