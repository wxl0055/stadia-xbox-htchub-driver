#include "xb_model.h"

#include <errno.h>

static void *worker_main(void *arg)
{
	struct xb_model *m = arg;

	for (;;) {
		pthread_mutex_lock(&m->lock);
		while (!m->shutdown_worker && !m->work_pending)
			pthread_cond_wait(&m->work_cv, &m->lock);
		if (m->shutdown_worker) {
			pthread_mutex_unlock(&m->lock);
			return NULL;
		}

		m->work_pending = false;
		m->work_running = true;
		pthread_mutex_unlock(&m->lock);

		xb_model_worker_drain(m);

		pthread_mutex_lock(&m->lock);
		m->work_running = false;
		pthread_cond_broadcast(&m->done_cv);
		pthread_mutex_unlock(&m->lock);
	}
}

void xb_model_init(struct xb_model *m, xb_model_send_fn send_fn, void *ctx)
{
	pthread_mutex_init(&m->lock, NULL);
	pthread_cond_init(&m->work_cv, NULL);
	pthread_cond_init(&m->done_cv, NULL);
	m->worker_started = false;
	m->shutdown_worker = false;
	m->work_pending = false;
	m->work_running = false;
	m->removed = false;
	m->stopping = false;
	m->dirty = false;
	m->output_may_be_active = false;
	m->requested_strong = 0;
	m->requested_weak = 0;
	m->host_last_strong = 0;
	m->host_last_weak = 0;
	m->send_fn = send_fn;
	m->send_ctx = ctx;
}

int xb_model_start_worker(struct xb_model *m)
{
	int rc;

	pthread_mutex_lock(&m->lock);
	if (m->worker_started) {
		pthread_mutex_unlock(&m->lock);
		return 0;
	}
	m->shutdown_worker = false;
	m->worker_started = true;
	rc = pthread_create(&m->worker, NULL, worker_main, m);
	if (rc != 0) {
		m->worker_started = false;
		pthread_mutex_unlock(&m->lock);
		return rc;
	}
	pthread_mutex_unlock(&m->lock);
	return 0;
}

void xb_model_stop_worker(struct xb_model *m)
{
	pthread_t tid;
	bool started;

	pthread_mutex_lock(&m->lock);
	started = m->worker_started;
	if (started) {
		m->shutdown_worker = true;
		tid = m->worker;
		m->worker_started = false;
	}
	pthread_cond_broadcast(&m->work_cv);
	pthread_mutex_unlock(&m->lock);

	if (started)
		pthread_join(tid, NULL);
}

void xb_model_destroy(struct xb_model *m)
{
	xb_model_stop_worker(m);
	pthread_cond_destroy(&m->done_cv);
	pthread_cond_destroy(&m->work_cv);
	pthread_mutex_destroy(&m->lock);
}

int xb_model_ff_request(struct xb_model *m, uint8_t strong, uint8_t weak)
{
	int accepted = 0;

	pthread_mutex_lock(&m->lock);
	if (!m->stopping && !m->removed) {
		m->requested_strong = strong;
		m->requested_weak = weak;
		m->dirty = true;
		/*
		 * schedule_work() is called under the same lock in the kernel
		 * draft. A running worker rechecks dirty in its drain loop.
		 */
		m->work_pending = true;
		if (m->worker_started)
			pthread_cond_signal(&m->work_cv);
		accepted = 1;
	}
	pthread_mutex_unlock(&m->lock);
	return accepted;
}

int xb_model_worker_step(struct xb_model *m)
{
	uint8_t strong, weak;
	int rc;

	pthread_mutex_lock(&m->lock);
	if (m->stopping || !m->dirty) {
		pthread_mutex_unlock(&m->lock);
		return 0;
	}

	strong = m->requested_strong;
	weak = m->requested_weak;
	m->dirty = false;
	if (strong || weak)
		m->output_may_be_active = true;
	pthread_mutex_unlock(&m->lock);

	rc = m->send_fn(m->send_ctx, strong, weak);

	pthread_mutex_lock(&m->lock);
	if (rc >= 0) {
		m->host_last_strong = strong;
		m->host_last_weak = weak;
		m->output_may_be_active = strong || weak;
	}
	/*
	 * On failure, host_last_* is unchanged and output_may_be_active stays
	 * conservative. A later FF callback sets dirty again; remove will
	 * retry a zero report if any nonzero output may be active.
	 */
	pthread_mutex_unlock(&m->lock);
	return 1;
}

void xb_model_worker_drain(struct xb_model *m)
{
	while (xb_model_worker_step(m))
		;
}

void xb_model_remove(struct xb_model *m)
{
	bool need_stop;
	int rc;

	pthread_mutex_lock(&m->lock);
	if (m->removed) {
		pthread_mutex_unlock(&m->lock);
		return;
	}
	m->removed = true;
	m->stopping = true;

	/* A nonzero request still pending means this is not truly idle. */
	need_stop = m->requested_strong || m->requested_weak;
	m->requested_strong = 0;
	m->requested_weak = 0;
	m->dirty = false;
	m->work_pending = false;

	/*
	 * cancel_work_sync() equivalent: pending work is dropped and an
	 * already-running worker is allowed to finish its current drain.
	 */
	while (m->work_running)
		pthread_cond_wait(&m->done_cv, &m->lock);

	need_stop = need_stop || m->output_may_be_active ||
		    m->host_last_strong || m->host_last_weak;
	pthread_mutex_unlock(&m->lock);

	if (!need_stop)
		return;

	rc = m->send_fn(m->send_ctx, 0, 0);
	if (rc >= 0) {
		pthread_mutex_lock(&m->lock);
		m->host_last_strong = 0;
		m->host_last_weak = 0;
		m->output_may_be_active = false;
		pthread_mutex_unlock(&m->lock);
	}
}

void xb_model_wait_quiescent(struct xb_model *m)
{
	pthread_mutex_lock(&m->lock);
	while (m->work_running || m->work_pending || m->dirty)
		pthread_cond_wait(&m->done_cv, &m->lock);
	pthread_mutex_unlock(&m->lock);
}
