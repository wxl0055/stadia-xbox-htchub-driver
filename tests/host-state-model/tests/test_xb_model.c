#define _POSIX_C_SOURCE 200809L

#include "xb_model.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define LOG_MAX 4096

struct transport {
	pthread_mutex_t lock;
	pthread_cond_t cv;

	uint8_t physical_strong;
	uint8_t physical_weak;
	unsigned int writes;
	unsigned int successes;
	unsigned int failures;
	int fail_next;

	bool block_nonzero;
	bool block_zero;
	bool in_send;
	uint8_t in_strong;
	uint8_t in_weak;

	uint8_t log_strong[LOG_MAX];
	uint8_t log_weak[LOG_MAX];
	int log_rc[LOG_MAX];
	unsigned int log_n;
};

static int fake_send(void *ctx, uint8_t strong, uint8_t weak)
{
	struct transport *t = ctx;
	bool block;
	int rc = 0;

	pthread_mutex_lock(&t->lock);
	block = (strong || weak) ? t->block_nonzero : t->block_zero;
	if (block) {
		t->in_send = true;
		t->in_strong = strong;
		t->in_weak = weak;
		pthread_cond_broadcast(&t->cv);
		while ((strong || weak) ? t->block_nonzero : t->block_zero)
			pthread_cond_wait(&t->cv, &t->lock);
		t->in_send = false;
	}

	if (t->fail_next > 0) {
		t->fail_next--;
		rc = -EIO;
		t->failures++;
	} else {
		t->physical_strong = strong;
		t->physical_weak = weak;
		t->successes++;
	}
	if (t->log_n < LOG_MAX) {
		t->log_strong[t->log_n] = strong;
		t->log_weak[t->log_n] = weak;
		t->log_rc[t->log_n] = rc;
		t->log_n++;
	}
	t->writes++;
	pthread_cond_broadcast(&t->cv);
	pthread_mutex_unlock(&t->lock);
	return rc;
}

static void transport_init(struct transport *t)
{
	memset(t, 0, sizeof(*t));
	pthread_mutex_init(&t->lock, NULL);
	pthread_cond_init(&t->cv, NULL);
}

static void transport_destroy(struct transport *t)
{
	pthread_cond_destroy(&t->cv);
	pthread_mutex_destroy(&t->lock);
}

static void sleep_ms(long ms)
{
	struct timespec ts;

	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (ms % 1000) * 1000000L;
	nanosleep(&ts, NULL);
}

static void add_ms(struct timespec *ts, long ms)
{
	ts->tv_sec += ms / 1000;
	ts->tv_nsec += (ms % 1000) * 1000000L;
	if (ts->tv_nsec >= 1000000000L) {
		ts->tv_sec++;
		ts->tv_nsec -= 1000000000L;
	}
}

static bool transport_wait_in_send(struct transport *t, bool nonzero,
				    long timeout_ms)
{
	struct timespec ts;
	bool ok = false;

	clock_gettime(CLOCK_REALTIME, &ts);
	add_ms(&ts, timeout_ms);
	pthread_mutex_lock(&t->lock);
	while (!(t->in_send &&
		 (((t->in_strong || t->in_weak) != 0) == nonzero))) {
		if (pthread_cond_timedwait(&t->cv, &t->lock, &ts) == ETIMEDOUT)
			break;
	}
	ok = t->in_send &&
	     (((t->in_strong || t->in_weak) != 0) == nonzero);
	pthread_mutex_unlock(&t->lock);
	return ok;
}

static void transport_block_nonzero(struct transport *t, bool block)
{
	pthread_mutex_lock(&t->lock);
	t->block_nonzero = block;
	pthread_cond_broadcast(&t->cv);
	pthread_mutex_unlock(&t->lock);
}

static void transport_block_zero(struct transport *t, bool block)
{
	pthread_mutex_lock(&t->lock);
	t->block_zero = block;
	pthread_cond_broadcast(&t->cv);
	pthread_mutex_unlock(&t->lock);
}

static bool transport_wait_physical(struct transport *t, uint8_t strong,
				    uint8_t weak, long timeout_ms)
{
	struct timespec ts;
	bool ok = false;

	clock_gettime(CLOCK_REALTIME, &ts);
	add_ms(&ts, timeout_ms);
	pthread_mutex_lock(&t->lock);
	while (t->physical_strong != strong || t->physical_weak != weak) {
		if (pthread_cond_timedwait(&t->cv, &t->lock, &ts) == ETIMEDOUT)
			break;
	}
	ok = t->physical_strong == strong && t->physical_weak == weak;
	pthread_mutex_unlock(&t->lock);
	return ok;
}

static unsigned int transport_writes(struct transport *t)
{
	unsigned int n;

	pthread_mutex_lock(&t->lock);
	n = t->writes;
	pthread_mutex_unlock(&t->lock);
	return n;
}

static void transport_snapshot(struct transport *t, uint8_t *strong,
			       uint8_t *weak, unsigned int *writes,
			       unsigned int *log_n)
{
	pthread_mutex_lock(&t->lock);
	*strong = t->physical_strong;
	*weak = t->physical_weak;
	*writes = t->writes;
	*log_n = t->log_n;
	pthread_mutex_unlock(&t->lock);
}

static int check_log(struct transport *t, unsigned int idx, uint8_t strong,
		     uint8_t weak, int rc)
{
	int result;

	pthread_mutex_lock(&t->lock);
	result = idx < t->log_n && t->log_strong[idx] == strong &&
		 t->log_weak[idx] == weak && t->log_rc[idx] == rc;
	pthread_mutex_unlock(&t->lock);
	return result;
}

struct remove_ctx {
	struct xb_model *m;
	pthread_mutex_t lock;
	pthread_cond_t cv;
	bool started;
	bool done;
};

static void *remove_thread(void *arg)
{
	struct remove_ctx *ctx = arg;

	pthread_mutex_lock(&ctx->lock);
	ctx->started = true;
	pthread_cond_broadcast(&ctx->cv);
	pthread_mutex_unlock(&ctx->lock);

	xb_model_remove(ctx->m);

	pthread_mutex_lock(&ctx->lock);
	ctx->done = true;
	pthread_cond_broadcast(&ctx->cv);
	pthread_mutex_unlock(&ctx->lock);
	return NULL;
}

static void remove_ctx_init(struct remove_ctx *ctx, struct xb_model *m)
{
	memset(ctx, 0, sizeof(*ctx));
	ctx->m = m;
	pthread_mutex_init(&ctx->lock, NULL);
	pthread_cond_init(&ctx->cv, NULL);
}

static void remove_ctx_wait_started(struct remove_ctx *ctx)
{
	pthread_mutex_lock(&ctx->lock);
	while (!ctx->started)
		pthread_cond_wait(&ctx->cv, &ctx->lock);
	pthread_mutex_unlock(&ctx->lock);
}

static bool remove_ctx_is_done(struct remove_ctx *ctx)
{
	bool done;

	pthread_mutex_lock(&ctx->lock);
	done = ctx->done;
	pthread_mutex_unlock(&ctx->lock);
	return done;
}

static void remove_ctx_destroy(struct remove_ctx *ctx)
{
	pthread_cond_destroy(&ctx->cv);
	pthread_mutex_destroy(&ctx->lock);
}

struct request_ctx {
	struct xb_model *m;
	unsigned int count;
};

static void *request_thread(void *arg)
{
	struct request_ctx *ctx = arg;
	unsigned int i;

	for (i = 0; i < ctx->count; i++) {
		if (i & 1)
			xb_model_ff_request(ctx->m, 0x40, 0x80);
		else
			xb_model_ff_request(ctx->m, 0, 0);
	}
	return NULL;
}

static int failures;

#define CHECK(cond)                                                         \
	do {                                                               \
		if (!(cond)) {                                             \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,       \
				__LINE__, #cond);                            \
			failures++;                                       \
			return;                                            \
		}                                                          \
	} while (0)

#define RUN(fn)                                                             \
	do {                                                               \
		int before = failures;                                     \
		fn();                                                     \
		if (failures == before)                                   \
			printf("[PASS] %s\n", #fn);                         \
		else                                                      \
			printf("[FAIL] %s\n", #fn);                         \
	} while (0)

static void test_normal_nonzero_then_stop(void)
{
	struct transport t;
	struct xb_model m;
	uint8_t s, w;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_ff_request(&m, 0x40, 0x80));
	xb_model_worker_drain(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0x40 && w == 0x80 && writes == 1);

	CHECK(xb_model_ff_request(&m, 0, 0));
	xb_model_worker_drain(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0 && w == 0 && writes == 2);
	CHECK(m.host_last_strong == 0 && m.host_last_weak == 0);
	CHECK(!m.output_may_be_active);

	xb_model_remove(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(writes == 2 && logs == 2);
	CHECK(check_log(&t, 0, 0x40, 0x80, 0));
	CHECK(check_log(&t, 1, 0, 0, 0));
	CHECK(!xb_model_ff_request(&m, 0x40, 0x40));
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_pending_zero_then_remove(void)
{
	struct transport t;
	struct xb_model m;
	uint8_t s, w;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_ff_request(&m, 0x60, 0x60));
	xb_model_worker_drain(&m);
	CHECK(m.output_may_be_active);

	/* Zero request is accepted but its worker has not run yet. */
	CHECK(xb_model_ff_request(&m, 0, 0));
	CHECK(t.physical_strong == 0x60 && t.physical_weak == 0x60);
	CHECK(m.dirty);

	xb_model_remove(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0 && w == 0);
	CHECK(writes == 2 && logs == 2);
	CHECK(check_log(&t, 0, 0x60, 0x60, 0));
	CHECK(check_log(&t, 1, 0, 0, 0));
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_truly_idle_remove_no_report(void)
{
	struct transport t;
	struct xb_model m;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	xb_model_remove(&m);
	transport_snapshot(&t, &(uint8_t){0}, &(uint8_t){0}, &writes, &logs);
	CHECK(writes == 0 && logs == 0);
	CHECK(!m.output_may_be_active);
	CHECK(!m.host_last_strong && !m.host_last_weak);
	CHECK(!xb_model_ff_request(&m, 1, 1));
	xb_model_remove(&m);
	CHECK(transport_writes(&t) == 0);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_requests_coalesce(void)
{
	struct transport t;
	struct xb_model m;
	uint8_t s, w;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_ff_request(&m, 10, 20));
	CHECK(xb_model_ff_request(&m, 30, 40));
	CHECK(xb_model_ff_request(&m, 50, 60));
	xb_model_worker_drain(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 50 && w == 60 && writes == 1);
	CHECK(check_log(&t, 0, 50, 60, 0));

	CHECK(xb_model_ff_request(&m, 0, 0));
	xb_model_worker_drain(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0 && w == 0 && writes == 2);
	xb_model_remove(&m);
	CHECK(transport_writes(&t) == 2);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_requests_coalesce_to_zero(void)
{
	struct transport t;
	struct xb_model m;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_ff_request(&m, 10, 20));
	CHECK(xb_model_ff_request(&m, 30, 40));
	CHECK(xb_model_ff_request(&m, 0, 0));
	xb_model_worker_drain(&m);
	transport_snapshot(&t, &(uint8_t){0}, &(uint8_t){0}, &writes, &logs);
	CHECK(writes == 1 && logs == 1);
	CHECK(check_log(&t, 0, 0, 0, 0));
	xb_model_remove(&m);
	CHECK(transport_writes(&t) == 1);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_nonzero_submit_failure_conservative_stop(void)
{
	struct transport t;
	struct xb_model m;
	uint8_t s, w;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	t.fail_next = 1;
	CHECK(xb_model_ff_request(&m, 0x80, 0x40));
	xb_model_worker_drain(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0 && w == 0 && writes == 1);
	CHECK(m.output_may_be_active);
	CHECK(m.host_last_strong == 0 && m.host_last_weak == 0);
	CHECK(check_log(&t, 0, 0x80, 0x40, -EIO));

	xb_model_remove(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0 && w == 0 && writes == 2 && logs == 2);
	CHECK(check_log(&t, 1, 0, 0, 0));
	CHECK(!m.output_may_be_active);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_zero_submit_failure_then_remove_retry(void)
{
	struct transport t;
	struct xb_model m;
	uint8_t s, w;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_ff_request(&m, 0x70, 0x20));
	xb_model_worker_drain(&m);
	CHECK(t.physical_strong == 0x70 && t.physical_weak == 0x20);

	t.fail_next = 1;
	CHECK(xb_model_ff_request(&m, 0, 0));
	xb_model_worker_drain(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0x70 && w == 0x20);
	CHECK(writes == 2 && logs == 2);
	CHECK(check_log(&t, 1, 0, 0, -EIO));
	CHECK(m.output_may_be_active);
	CHECK(m.host_last_strong == 0x70 && m.host_last_weak == 0x20);

	xb_model_remove(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0 && w == 0);
	CHECK(writes == 3 && logs == 3);
	CHECK(check_log(&t, 2, 0, 0, 0));
	CHECK(!m.output_may_be_active);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_remove_stop_submit_failure_leaves_unconfirmed_state(void)
{
	struct transport t;
	struct xb_model m;
	uint8_t s, w;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_ff_request(&m, 0x70, 0x20));
	xb_model_worker_drain(&m);
	CHECK(t.physical_strong == 0x70 && t.physical_weak == 0x20);

	/* The stop report submitted by remove itself fails at the transport. */
	t.fail_next = 1;
	xb_model_remove(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0x70 && w == 0x20);
	CHECK(writes == 2 && logs == 2);
	CHECK(check_log(&t, 1, 0, 0, -EIO));
	/*
	 * The driver must not pretend the motors are stopped: the host has no
	 * device acknowledgement, and this zero submit failed. In the kernel
	 * remove then proceeds with teardown; this model has no later retry.
	 */
	CHECK(m.output_may_be_active);
	CHECK(m.host_last_strong == 0x70 && m.host_last_weak == 0x20);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_repeated_zero_stop(void)
{
	struct transport t;
	struct xb_model m;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_ff_request(&m, 1, 1));
	xb_model_worker_drain(&m);
	CHECK(xb_model_ff_request(&m, 0, 0));
	xb_model_worker_drain(&m);
	CHECK(transport_writes(&t) == 2);

	/* An explicit repeated stop is still submitted, not silently lost. */
	CHECK(xb_model_ff_request(&m, 0, 0));
	xb_model_worker_drain(&m);
	transport_snapshot(&t, &(uint8_t){0}, &(uint8_t){0}, &writes, &logs);
	CHECK(writes == 3 && logs == 3);
	CHECK(check_log(&t, 2, 0, 0, 0));
	xb_model_remove(&m);
	CHECK(transport_writes(&t) == 3);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_worker_inflight_nonzero_remove_waits_and_stops(void)
{
	struct transport t;
	struct xb_model m;
	struct remove_ctx rc;
	pthread_t tid;
	uint8_t s, w;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_start_worker(&m) == 0);
	transport_block_nonzero(&t, true);
	CHECK(xb_model_ff_request(&m, 0x30, 0x40));
	CHECK(transport_wait_in_send(&t, true, 1000));

	remove_ctx_init(&rc, &m);
	CHECK(pthread_create(&tid, NULL, remove_thread, &rc) == 0);
	remove_ctx_wait_started(&rc);
	sleep_ms(50);
	CHECK(!remove_ctx_is_done(&rc));

	transport_block_nonzero(&t, false);
	CHECK(pthread_join(tid, NULL) == 0);
	CHECK(remove_ctx_is_done(&rc));
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0 && w == 0);
	CHECK(writes == 2 && logs == 2);
	CHECK(check_log(&t, 0, 0x30, 0x40, 0));
	CHECK(check_log(&t, 1, 0, 0, 0));

	remove_ctx_destroy(&rc);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_worker_inflight_zero_remove_no_extra_stop(void)
{
	struct transport t;
	struct xb_model m;
	struct remove_ctx rc;
	pthread_t tid;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_start_worker(&m) == 0);
	CHECK(xb_model_ff_request(&m, 0x30, 0x40));
	CHECK(transport_wait_physical(&t, 0x30, 0x40, 1000));

	transport_block_zero(&t, true);
	CHECK(xb_model_ff_request(&m, 0, 0));
	CHECK(transport_wait_in_send(&t, false, 1000));

	remove_ctx_init(&rc, &m);
	CHECK(pthread_create(&tid, NULL, remove_thread, &rc) == 0);
	remove_ctx_wait_started(&rc);
	sleep_ms(50);
	CHECK(!remove_ctx_is_done(&rc));

	transport_block_zero(&t, false);
	CHECK(pthread_join(tid, NULL) == 0);
	CHECK(remove_ctx_is_done(&rc));
	transport_snapshot(&t, &(uint8_t){0}, &(uint8_t){0}, &writes, &logs);
	CHECK(writes == 2 && logs == 2);
	CHECK(check_log(&t, 0, 0x30, 0x40, 0));
	CHECK(check_log(&t, 1, 0, 0, 0));

	remove_ctx_destroy(&rc);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_new_request_during_worker_send(void)
{
	struct transport t;
	struct xb_model m;
	uint8_t s, w;
	unsigned int writes, logs;

	transport_init(&t);
	xb_model_init(&m, fake_send, &t);
	CHECK(xb_model_start_worker(&m) == 0);
	transport_block_nonzero(&t, true);
	CHECK(xb_model_ff_request(&m, 0x10, 0x20));
	CHECK(transport_wait_in_send(&t, true, 1000));
	CHECK(xb_model_ff_request(&m, 0x50, 0x60));
	transport_block_nonzero(&t, false);

	CHECK(transport_wait_physical(&t, 0x50, 0x60, 1000));
	xb_model_wait_quiescent(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0x50 && w == 0x60);
	CHECK(writes == 2 && logs == 2);
	CHECK(check_log(&t, 0, 0x10, 0x20, 0));
	CHECK(check_log(&t, 1, 0x50, 0x60, 0));

	CHECK(xb_model_ff_request(&m, 0, 0));
	xb_model_wait_quiescent(&m);
	transport_snapshot(&t, &s, &w, &writes, &logs);
	CHECK(s == 0 && w == 0 && writes == 3);
	xb_model_remove(&m);
	CHECK(transport_writes(&t) == 3);
	xb_model_destroy(&m);
	transport_destroy(&t);
}

static void test_concurrent_request_remove_stress(void)
{
	unsigned int iter;

	for (iter = 0; iter < 200; iter++) {
		struct transport t;
		struct xb_model m;
		struct request_ctx rq;
		pthread_t tid;
		uint8_t s, w;
		unsigned int writes, logs;

		transport_init(&t);
		xb_model_init(&m, fake_send, &t);
		if (xb_model_start_worker(&m) != 0) {
			failures++;
			xb_model_destroy(&m);
			transport_destroy(&t);
			return;
		}
		/*
		 * Start from a nonzero physical output so that this test also
		 * exercises the remove path after requests have been sent. If
		 * remove wins the race, it still has to submit a zero report.
		 */
		xb_model_ff_request(&m, 0x20, 0x20);
		if (!transport_wait_physical(&t, 0x20, 0x20, 1000)) {
			fprintf(stderr, "FAIL stress iter=%u initial nonzero not sent\n",
				iter);
			failures++;
			xb_model_destroy(&m);
			transport_destroy(&t);
			return;
		}
		rq.m = &m;
		rq.count = 1000;
		if (pthread_create(&tid, NULL, request_thread, &rq) != 0) {
			failures++;
			xb_model_destroy(&m);
			transport_destroy(&t);
			return;
		}
		xb_model_remove(&m);
		pthread_join(tid, NULL);
		transport_snapshot(&t, &s, &w, &writes, &logs);
		if (s != 0 || w != 0) {
			fprintf(stderr,
				"FAIL stress iter=%u final physical=%u/%u\n",
				iter, s, w);
			failures++;
			xb_model_destroy(&m);
			transport_destroy(&t);
			return;
		}
		xb_model_destroy(&m);
		transport_destroy(&t);
	}
}

int main(void)
{
	RUN(test_normal_nonzero_then_stop);
	RUN(test_pending_zero_then_remove);
	RUN(test_truly_idle_remove_no_report);
	RUN(test_requests_coalesce);
	RUN(test_requests_coalesce_to_zero);
	RUN(test_nonzero_submit_failure_conservative_stop);
	RUN(test_zero_submit_failure_then_remove_retry);
	RUN(test_remove_stop_submit_failure_leaves_unconfirmed_state);
	RUN(test_repeated_zero_stop);
	RUN(test_worker_inflight_nonzero_remove_waits_and_stops);
	RUN(test_worker_inflight_zero_remove_no_extra_stop);
	RUN(test_new_request_during_worker_send);
	RUN(test_concurrent_request_remove_stress);

	if (failures != 0) {
		fprintf(stderr, "TOTAL FAILURES: %d\n", failures);
		return 1;
	}
	printf("ALL HOST MODEL TESTS PASSED\n");
	return 0;
}
