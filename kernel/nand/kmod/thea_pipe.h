/* SPDX-License-Identifier: Dual MIT/GPL */
/*
 * Read-ahead for a run of pages: a worker (normally on another core) fetches raw pages into a small ring while the
 * caller decodes the ones already there, so transfer time and error-correction time overlap.
 *
 *   thea_pipe_start(p, pages, n);
 *   for each of the n pages, in order:  raw = thea_pipe_next(p);  ...decode raw (NULL: the read failed)...  thea_pipe_done(p);
 *   thea_pipe_finish(p);                  (also after stopping early; required before the next start)
 *
 * One user at a time. The read function is called from one thread at a time.
 */
#ifndef THEA_PIPE_H
#define THEA_PIPE_H
#include <linux/semaphore.h>
#include <linux/types.h>
#include <linux/workqueue.h>
#include "thea_nand.h"

#define THEA_PIPE_PAGES 130              /* most pages in one run: a 128 KiB request at 1024 payload bytes, unaligned */
#define THEA_PIPE_RING  4

typedef int (*thea_pipe_read_fn)(void *ctx, u32 page, u8 *raw);

struct thea_pipe {
	thea_pipe_read_fn rd;
	void *ctx;
	struct workqueue_struct *wq;
	struct work_struct work;
	struct semaphore filled, empty;
	u8 *ring[THEA_PIPE_RING];
	int err[THEA_PIPE_RING];
	u32 pages[THEA_PIPE_PAGES];
	unsigned n, out;
	bool stop, running;
};

int  thea_pipe_init(struct thea_pipe *p, thea_pipe_read_fn rd, void *ctx);
void thea_pipe_exit(struct thea_pipe *p);
void thea_pipe_start(struct thea_pipe *p, const u32 *pages, unsigned n);   /* pages may be p->pages itself */
const u8 *thea_pipe_next(struct thea_pipe *p);
void thea_pipe_done(struct thea_pipe *p);
void thea_pipe_finish(struct thea_pipe *p);
#endif
