/* SPDX-License-Identifier: GPL-2.0 */
/* Turns the card's frames into samples. No kernel calls in here, so that tools/test-mt7925.c can test it.
 *
 * At 40 MS/s the card writes groups of three words: sample, zero, sample. A frame is 1024 words, so the groups shift by one from
 * frame to frame (the phase: how many words into a group the frame starts), and word 0 is overwritten with the frame's header.
 */
#define WFPV_WORDS	1024
#define WFPV_MAX	683	/* samples in a frame: 683, or 682 in phase 1 */

static inline int wfpv_phase_fits(const u32 *w, u32 phase)
{
	u32 k, any = 0;

	for (k = (4 - phase) % 3 + 3; k < WFPV_WORDS; k += 63)
		any |= w[k];
	return !any;
}

/* halfway between two samples, for each half of the word (14-bit two's complement) */
static inline u32 wfpv_mid(u32 a, u32 b)
{
	s32 i = ((s32)(a << 2) >> 18) + ((s32)(b << 2) >> 18), q = ((s32)(a << 18) >> 18) + ((s32)(b << 18) >> 18);

	return ((u32)(i >> 1) & 0x3fff) << 16 | ((u32)(q >> 1) & 0x3fff);
}

/* Returns the number of samples. *phase is the expected phase and becomes the next frame's; *last the last sample.
 * *slips counts frames that were not where they should be: samples are missing before them. */
static inline u32 wfpv_unpack(const u32 *w, u32 *out, u32 *phase, u32 *last, u32 *slips)
{
	u32 p = *phase, k, n = 0;

	if (!wfpv_phase_fits(w, p)) {
		(*slips)++;
		for (k = 1; k < 3; k++)
			if (wfpv_phase_fits(w, (p + k) % 3)) {
				p = (p + k) % 3;
				break;
			}
	}
	switch (p) {
	case 0:		/* H z s | s z s | ... | s : the header took a sample's place */
		out[n++] = wfpv_mid(*last, w[2]);
		out[n++] = w[2];
		k = 3;
		break;
	case 1:		/* z s | s z s | ... | s z */
		out[n++] = w[1];
		k = 2;
		break;
	default:	/* H | s z s | ... | s z s */
		out[n++] = wfpv_mid(*last, w[1]);
		k = 1;
	}
	for (; k + 2 < WFPV_WORDS; k += 3) {
		out[n++] = w[k];
		out[n++] = w[k + 2];
	}
	if (k < WFPV_WORDS)
		out[n++] = w[k];
	*last = out[n - 1];
	*phase = (p + 1) % 3;
	return n;
}
