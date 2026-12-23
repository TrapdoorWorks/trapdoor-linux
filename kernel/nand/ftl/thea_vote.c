#include "thea_compat.h"
#include "thea_vote.h"

int thea_vote_init(struct thea_vote *v, int votes)
{
	memset(v, 0, sizeof *v);
	v->votes = votes < 1 ? 1 : votes > 2 ? 2 : votes;
	v->buf = THEA_ALLOC(5 * THEA_RAW_SIZE);
	return v->buf ? 0 : -12;
}

void thea_vote_free(struct thea_vote *v)
{
	THEA_FREE(v->buf);
	v->buf = NULL;
}

int thea_vote_read(struct thea_vote *v, thea_read_raw_fn rd, void *ctx, uint32_t pg, uint8_t raw[THEA_RAW_SIZE])
{
	uint8_t *second = v->buf, *extra = v->buf + THEA_RAW_SIZE, *out = v->buf + 4 * THEA_RAW_SIZE;
	if (rd(ctx, pg, raw)) return -1;
	v->raw_reads++; v->pages++;
	if (v->votes < 2) return 0;

	if (rd(ctx, pg, second)) return -1;
	v->raw_reads++;
	if (!memcmp(raw, second, THEA_RAW_SIZE)) return 0;

	v->mismatches++;
	for (int i = 0; i < 3; i++) {                        /* reads 3..5 */
		if (rd(ctx, pg, extra + i * THEA_RAW_SIZE)) return -1;
		v->raw_reads++;
	}
	const uint8_t *r[5] = { raw, second, extra, extra + THEA_RAW_SIZE, extra + 2 * THEA_RAW_SIZE };
	int unresolved = 0;
	for (unsigned k = 0; k < THEA_RAW_SIZE; k++) {
		int best = 0, bestn = 0;
		for (int p = 0; p < 5; p++) {
			int c = 0;
			for (int q = 0; q < 5; q++) c += r[q][k] == r[p][k];
			if (c > bestn) { bestn = c; best = p; }
		}
		out[k] = r[best][k];
		if (bestn * 2 <= 5) unresolved = 1;
	}
	if (unresolved) v->no_majority++;
	memcpy(raw, out, THEA_RAW_SIZE);
	return 0;
}
