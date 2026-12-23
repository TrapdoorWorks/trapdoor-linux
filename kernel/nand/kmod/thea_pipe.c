// SPDX-License-Identifier: Dual MIT/GPL
/* Page read-ahead on a second thread. See thea_pipe.h. */
#include <linux/cpumask.h>
#include <linux/slab.h>
#include <linux/smp.h>
#include <linux/string.h>
#include "thea_pipe.h"

static void pipe_work(struct work_struct *w)
{
	struct thea_pipe *p = container_of(w, struct thea_pipe, work);

	for (unsigned i = 0; i < p->n; i++) {
		unsigned s = i % THEA_PIPE_RING;

		down(&p->empty);
		if (READ_ONCE(p->stop)) break;
		p->err[s] = p->rd(p->ctx, p->pages[i], p->ring[s]);
		up(&p->filled);
	}
}

int thea_pipe_init(struct thea_pipe *p, thea_pipe_read_fn rd, void *ctx)
{
	p->rd = rd;
	p->ctx = ctx;
	p->running = false;
	INIT_WORK(&p->work, pipe_work);
	for (int i = 0; i < THEA_PIPE_RING; i++) {
		p->ring[i] = kmalloc(THEA_RAW176, GFP_KERNEL);
		if (!p->ring[i]) goto fail;
	}
	/* the root filesystem is read through this, so it needs a rescuer thread */
	p->wq = alloc_workqueue("thea_pipe", WQ_MEM_RECLAIM | WQ_HIGHPRI, 1);
	if (p->wq) return 0;
fail:
	thea_pipe_exit(p);
	return -ENOMEM;
}

void thea_pipe_exit(struct thea_pipe *p)
{
	if (p->wq) destroy_workqueue(p->wq);
	p->wq = NULL;
	for (int i = 0; i < THEA_PIPE_RING; i++) {
		kfree(p->ring[i]);
		p->ring[i] = NULL;
	}
}

void thea_pipe_start(struct thea_pipe *p, const u32 *pages, unsigned n)
{
	if (pages != p->pages) memcpy(p->pages, pages, n * sizeof *pages);
	p->n = n;
	p->out = 0;
	p->stop = false;
	sema_init(&p->filled, 0);
	sema_init(&p->empty, THEA_PIPE_RING);
	p->running = n > 1;                     /* one page is not worth waking another core */
	if (p->running) {
		/* on the core after ours: an unbound worker often landed on the caller's core, and the two took turns */
		unsigned cpu = cpumask_next(raw_smp_processor_id(), cpu_online_mask);

		if (cpu >= nr_cpu_ids) cpu = cpumask_first(cpu_online_mask);
		queue_work_on(cpu, p->wq, &p->work);
	}
}

const u8 *thea_pipe_next(struct thea_pipe *p)
{
	unsigned s = p->out % THEA_PIPE_RING;

	if (p->running) down(&p->filled);
	else p->err[s] = p->rd(p->ctx, p->pages[p->out], p->ring[s]);
	return p->err[s] ? NULL : p->ring[s];
}

void thea_pipe_done(struct thea_pipe *p)
{
	p->out++;
	if (p->running) up(&p->empty);
}

void thea_pipe_finish(struct thea_pipe *p)
{
	if (!p->running) return;
	WRITE_ONCE(p->stop, true);
	up(&p->empty);                          /* in case the worker waits for room */
	flush_work(&p->work);
	p->running = false;
}
