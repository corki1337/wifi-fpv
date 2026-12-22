/* SPDX-License-Identifier: GPL-2.0 */
/* Tests unpack.h with frames as the card makes them: gcc -O2 -Wall -o /tmp/t mt7925/test.c && /tmp/t */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef int32_t s32;
#include "unpack.h"

static u32 sample(uint64_t n) { return (u32)((n * 7 + 1) % 8191) << 16 | (u32)((8191 - n % 8191) & 0x3fff); }	/* never zero */
static u32 word(uint64_t g) { return g % 3 == 1 ? 0 : sample(g / 3 * 2 + (g % 3 == 2)); }

int main(void)
{
	u32 w[WFPV_WORDS], out[WFPV_MAX], phase = 0, last = 0, slips = 0, n;
	uint64_t g = 0, s = 0, wrong = 0, mids = 0, total = 0;
	int f, k;

	for (f = 0; f < 30000; f++) {
		if (f % 1000 == 999) {			/* overtaken by one or two rounds of 64 pages */
			g += 65536 * (1 + f / 1000 % 2);
			s = g / 3 * 2 + (g % 3 != 0);
		}
		for (k = 0; k < WFPV_WORDS; k++)
			w[k] = word(g + k);
		w[0] = 0x38001000;
		n = wfpv_unpack(w, out, &phase, &last, &slips);
		if (n != (g % 3 == 1 ? 682 : 683))
			return printf("frame %d: %u samples\n", f, n), 1;
		for (k = 0; k < (int)n; k++, s++) {
			if (out[k] == sample(s))
				continue;
			if (k == 0 && g % 3 != 1)
				mids++;			/* the one under the header, made up */
			else
				wrong++;
		}
		g += WFPV_WORDS;
		total += n;
	}
	/* halfway, with signs */
	if (wfpv_mid(0x3ffe << 16 | 10, 0x3ffc << 16 | 20) != (0x3ffdu << 16 | 15) || wfpv_mid(0x2000 << 16, 0x1fff << 16) != 0x3fffu << 16)
		return printf("wrong middle\n"), 1;
	printf("%llu samples, %llu wrong, %llu filled in, %u gaps found of 30\n", (unsigned long long)total, (unsigned long long)wrong, (unsigned long long)mids, slips);
	return wrong || slips != 30;
}
