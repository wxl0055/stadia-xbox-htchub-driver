#ifndef XB_MODEL_H
#define XB_MODEL_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * Host-only model of the proposed stadia_htchub state machine.
 *
 * This is NOT kernel code and does not model HID/Bluetooth transport internals.
 * It models the lock-protected requested/submitted/stopping state, a
 * schedule_work-like single worker, cancel_work_sync-like cancellation, and
 * a synchronous fail-able host send callback.
 */
typedef int (*xb_model_send_fn)(void *ctx, uint8_t strong, uint8_t weak);

struct xb_model {
	pthread_mutex_t lock;
	pthread_cond_t work_cv;
	pthread_cond_t done_cv;
	pthread_t worker;

	bool worker_started;
	bool shutdown_worker;
	bool work_pending;
	bool work_running;
	bool removed;

	/* Protected by lock. */
	bool stopping;
	bool dirty;
	bool output_may_be_active;
	uint8_t requested_strong;
	uint8_t requested_weak;
	uint8_t host_last_strong;
	uint8_t host_last_weak;

	xb_model_send_fn send_fn;
	void *send_ctx;
};

void xb_model_init(struct xb_model *m, xb_model_send_fn send_fn, void *ctx);
int xb_model_start_worker(struct xb_model *m);
void xb_model_stop_worker(struct xb_model *m);
void xb_model_destroy(struct xb_model *m);

int xb_model_ff_request(struct xb_model *m, uint8_t strong, uint8_t weak);
void xb_model_worker_drain(struct xb_model *m);
int xb_model_worker_step(struct xb_model *m);
void xb_model_remove(struct xb_model *m);
void xb_model_wait_quiescent(struct xb_model *m);

#endif
