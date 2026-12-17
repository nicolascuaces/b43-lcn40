/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * LCN40-PHY portable core: compatibility layer.
 * The core builds both inside the Linux kernel (b43) and as a user-space
 * program (offline verifier); a future macOS port only needs this file.
 */
#ifndef LCN40_PORT_H_
#define LCN40_PORT_H_

#define LCN40_PRINTF(f, a)	__attribute__((format(printf, f, a)))

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/errno.h>
#include <linux/gcd.h>
#include <linux/math64.h>
#include <linux/stdarg.h>
#include <linux/sprintf.h>
static inline u64 lcn40_div64(u64 a, u32 b)
{
	return div_u64(a, b);
}
#else
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
static inline u64 lcn40_div64(u64 a, u32 b)
{
	return a / b;
}
static inline unsigned long gcd(unsigned long a, unsigned long b)
{
	while (b) {
		unsigned long t = a % b;

		a = b;
		b = t;
	}
	return a;
}
#endif

static inline u16 lcn40_le16(const u8 *p)
{
	return (u16)(p[0] | (p[1] << 8));
}

static inline u32 lcn40_le32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

#endif /* LCN40_PORT_H_ */
