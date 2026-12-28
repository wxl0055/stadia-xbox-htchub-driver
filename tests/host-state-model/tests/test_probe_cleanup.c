#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*
 * Host-only resource-accounting model for the HTC 4.14 HID/input/FF probe
 * failure path. It is derived from these kernel source paths (read-only):
 *
 *   drivers/base/dd.c:374+ really_probe()
 *     On probe failure devres_release_all() frees devm data/report.
 *   drivers/hid/hid-core.c:2493+ hid_device_probe()
 *     A failed probe is not followed by the driver's remove callback.
 *   drivers/hid/hid-core.c:1786+ hid_hw_start()
 *     On hid_connect() failure the low-level stop is called.
 *   drivers/hid/hid-input.c hidinput_connect()/hidinput_disconnect()
 *     Failed connect unregisters/frees every hidinput.
 *   drivers/input/input.c input_unregister_device()/input_free_device()
 *     Drop the input core's reference; a driver-held extra reference keeps
 *     the input_dev, and therefore dev->ff, alive.
 *   drivers/input/ff-core.c input_ff_destroy()
 *     Frees FF state once and clears dev->ff; a later call is a no-op.
 *
 * This is NOT kernel code and does not execute workqueues, timers, locks or
 * HID transport. It only demonstrates the reference/ownership accounting and
 * the ordering hazard that the draft cleanup function is intended to close.
 * A passing model is not device or fault-injection validation.
 */

struct sim_input {
	bool allocated;
	int refs;
	bool registered;
	bool ff_alive;
	bool timer_armed;
	bool work_pending;
	bool evdev_open;
	unsigned int release_calls;
	unsigned int ff_destroy_calls;
	unsigned int cancel_work_calls;
};

struct sim {
	struct sim_input first;
	struct sim_input second;
	bool data_alive;
	bool report_allocated;
	bool data_input_published;
	bool stopping;
	bool dirty;
	unsigned int stop_reports;
};

static void sim_reset(struct sim *s)
{
	memset(s, 0, sizeof(*s));
}

static void input_alloc(struct sim_input *in)
{
	/* input_allocate_device(): initial reference held by the input core. */
	in->allocated = true;
	in->refs = 1;
}

static void driver_input_get(struct sim_input *in)
{
	/* input_get_device() in stadia_htchub_input_configured(). */
	if (in->allocated)
		in->refs++;
}

static void sim_ff_create(struct sim_input *in)
{
	/* input_ff_create_memless() succeeded; dev->ff != NULL. */
	if (in->allocated)
		in->ff_alive = true;
}

static void sim_input_register_ok(struct sim_input *in)
{
	in->registered = true;
}

static void sim_ff_play(struct sim_input *in)
{
	/* ml play_effect() would schedule ff_worker and arm the helper timer. */
	if (in->ff_alive && in->evdev_open) {
		in->timer_armed = true;
		in->work_pending = true;
	}
}

static void sim_cancel_work_sync(struct sim_input *in)
{
	/*
	 * Model only the pending case. A worker that is already running and
	 * is waited for by cancel_work_sync() is covered by test_xb_model.
	 */
	in->cancel_work_calls++;
	in->work_pending = false;
}

static void sim_input_ff_destroy(struct sim_input *in)
{
	/*
	 * input_ff_destroy(): ff->destroy (ml_ff_destroy) does del_timer_sync;
	 * the core then frees FF state and sets dev->ff = NULL.
	 */
	if (in->ff_alive) {
		in->ff_destroy_calls++;
		in->timer_armed = false;
		in->ff_alive = false;
	}
}

static void input_put(struct sim_input *in)
{
	if (!in->allocated || in->refs <= 0)
		return;
	in->refs--;
	if (in->refs == 0) {
		/*
		 * input_dev_release(): calls input_ff_destroy() and frees the
		 * input_dev. A second FF destroy is a documented no-op.
		 */
		in->release_calls++;
		sim_input_ff_destroy(in);
		in->allocated = false;
	}
}

static void input_unregister(struct sim_input *in)
{
	/* input_unregister_device(): unregister and drop the core reference. */
	if (in->registered) {
		in->registered = false;
		input_put(in);
	}
}

static void input_free_unregistered(struct sim_input *in)
{
	/* hidinput_disconnect(): input_free_device() on a never-registered dev. */
	if (in->allocated && !in->registered)
		input_put(in);
}

static void hidinput_disconnect_one(struct sim_input *in)
{
	/* hidinput_disconnect(): exactly one of unregister or free per input. */
	if (in->registered)
		input_unregister(in);
	else
		input_free_unregistered(in);
}

static void evdev_flush_on_unregister(struct sim_input *in)
{
	/*
	 * If a client had opened evdev and had an active FF effect, evdev's
	 * disconnect flushes effects. The zero playback can schedule work.
	 * In this model the helper timer is stopped by the flush; the pending
	 * zero-report work remains, which is the hazard of interest.
	 */
	if (in->evdev_open && in->ff_alive) {
		in->work_pending = true;
		in->timer_armed = false;
	}
}

static void hidinput_unwind(struct sim *s)
{
	evdev_flush_on_unregister(&s->first);
	evdev_flush_on_unregister(&s->second);
	hidinput_disconnect_one(&s->first);
	hidinput_disconnect_one(&s->second);
}

static void devres_release(struct sim *s)
{
	/* really_probe() failed: devres_release_all() frees data and report. */
	s->data_alive = false;
	s->report_allocated = false;
}

/*
 * Draft stadia_htchub_cleanup_failed_probe(): cancels work and destroys FF before
 * dropping the extra input reference. It intentionally sends no HID report.
 */
static void draft_cleanup_failed_probe(struct sim *s)
{
	if (!s->data_alive || !s->data_input_published)
		return;

	s->stopping = true;
	s->dirty = false;
	sim_cancel_work_sync(&s->first);
	sim_input_ff_destroy(&s->first);
	s->data_input_published = false;
	input_put(&s->first);
}

/*
 * Draft normal remove order:
 *   stopping; cancel_work_sync; optional stop report; hid_hw_stop (unregister
 *   input); input_ff_destroy; input_put_device.
 */
static void draft_remove(struct sim *s)
{
	if (!s->data_alive)
		return;

	s->stopping = true;
	s->dirty = false;
	sim_cancel_work_sync(&s->first);
	/* This modeled case is idle, so no stop report is submitted. */
	hidinput_disconnect_one(&s->first);
	sim_input_ff_destroy(&s->first);
	s->data_input_published = false;
	input_put(&s->first);
}

static unsigned int failures;

#define CHECK(cond)                                                         \
	do {                                                               \
		if (!(cond)) {                                             \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,       \
				__LINE__, #cond);                            \
			failures++;                                        \
			return;                                            \
		}                                                          \
	} while (0)

#define RUN(fn)                                                             \
	do {                                                               \
		unsigned int before = failures;                            \
		fn();                                                     \
		printf("[%s] %s\n", failures == before ? "PASS" : "FAIL",  \
		       #fn);                                               \
	} while (0)

static void setup_first_input_configured(struct sim *s)
{
	sim_reset(s);
	s->data_alive = true;
	s->report_allocated = true;
	input_alloc(&s->first);
	driver_input_get(&s->first);
	sim_ff_create(&s->first);
	s->data_input_published = true;
}

static void setup_second_input_failure(struct sim *s)
{
	/* First input was registered; the second input fails registration. */
	sim_input_register_ok(&s->first);
	input_alloc(&s->second);
	/* stadia_htchub_input_configured() returns early for a second hidinput. */
	/* Second registration failed: registered stays false. */
	hidinput_unwind(s);
}

static void test_old_probe_leaks_input_and_ff(void)
{
	struct sim s;

	setup_first_input_configured(&s);
	setup_second_input_failure(&s);

	CHECK(s.data_alive);
	CHECK(s.first.refs == 1);
	CHECK(s.first.allocated);
	CHECK(s.first.ff_alive);
	CHECK(s.first.release_calls == 0);
	CHECK(s.first.ff_destroy_calls == 0);
	CHECK(!s.first.work_pending);

	/* test10 probe returns directly; HID core does not call remove. */
	devres_release(&s);
	CHECK(!s.data_alive && !s.report_allocated);
	CHECK(s.first.refs == 1);
	CHECK(s.first.allocated);
	CHECK(s.first.ff_alive);
	CHECK(s.first.release_calls == 0);
}

static void test_draft_probe_cleanup_releases_input_and_ff(void)
{
	struct sim s;

	setup_first_input_configured(&s);
	setup_second_input_failure(&s);

	CHECK(s.first.refs == 1);
	CHECK(s.first.ff_alive);
	CHECK(s.data_input_published);

	/* The draft calls this from stadia_htchub_probe() before returning the error. */
	draft_cleanup_failed_probe(&s);
	CHECK(s.first.refs == 0);
	CHECK(!s.first.allocated);
	CHECK(!s.first.ff_alive);
	CHECK(s.first.release_calls == 1);
	CHECK(s.first.ff_destroy_calls == 1);
	CHECK(s.first.cancel_work_calls == 1);
	CHECK(!s.data_input_published);
	CHECK(s.data_alive);
	CHECK(s.stop_reports == 0);

	devres_release(&s);
	CHECK(!s.data_alive && !s.report_allocated);
	CHECK(s.first.release_calls == 1);
	CHECK(s.first.ff_destroy_calls == 1);
}

static void test_old_probe_pending_work_survives_devres_free(void)
{
	struct sim s;

	setup_first_input_configured(&s);
	sim_input_register_ok(&s.first);
	s.first.evdev_open = true;

	/*
	 * Model a client opening the first registered input and starting an FF
	 * effect in the window before the second input fails to register.
	 */
	sim_ff_play(&s.first);
	CHECK(s.first.ff_alive && s.first.work_pending && s.first.timer_armed);

	input_alloc(&s.second);
	/* The second registration fails and hidinput_disconnect unwinds. */
	hidinput_unwind(&s);
	CHECK(s.first.work_pending);
	CHECK(!s.first.timer_armed);
	CHECK(s.first.refs == 1);
	CHECK(s.first.ff_alive);

	/* test10 does not cancel work before probe failure frees devres data. */
	devres_release(&s);
	CHECK(!s.data_alive && !s.report_allocated);
	CHECK(s.first.work_pending);
	CHECK(s.first.ff_alive);
	CHECK(s.first.refs == 1);
	/*
	 * Hazard: a work item embedded in freed data remains pending while its
	 * input_dev/FF object stays alive. This is a modeled ordering hazard,
	 * not a demonstration that such a FF timing window occurs in practice.
	 */
	CHECK(!s.first.cancel_work_calls);
}

static void test_draft_probe_cleanup_cancels_pending_work_before_devres(void)
{
	struct sim s;

	setup_first_input_configured(&s);
	sim_input_register_ok(&s.first);
	s.first.evdev_open = true;
	sim_ff_play(&s.first);
	input_alloc(&s.second);
	hidinput_unwind(&s);
	CHECK(s.first.work_pending);

	/*
	 * Cleanup reads/cancels data while it is still valid, destroys FF and
	 * drops the extra reference; only afterwards does probe return and
	 * devres free data/report.
	 */
	CHECK(s.data_alive);
	draft_cleanup_failed_probe(&s);
	CHECK(s.data_alive);
	CHECK(!s.first.work_pending);
	CHECK(!s.first.timer_armed);
	CHECK(!s.first.ff_alive);
	CHECK(s.first.refs == 0);
	CHECK(s.first.cancel_work_calls == 1);
	CHECK(s.first.ff_destroy_calls == 1);

	devres_release(&s);
	CHECK(!s.data_alive && !s.report_allocated);
	CHECK(!s.first.work_pending);
	CHECK(s.first.ff_destroy_calls == 1);
}

static void test_report_allocation_failure_releases_extra_ref(void)
{
	struct sim s;

	sim_reset(&s);
	s.data_alive = true;
	s.report_allocated = false; /* devm_kzalloc() failed */
	input_alloc(&s.first);
	driver_input_get(&s.first);
	/* Error path in stadia_htchub_input_configured(): input_put_device(). */
	input_put(&s.first);
	CHECK(s.first.refs == 1);
	CHECK(!s.first.ff_alive);
	CHECK(!s.data_input_published);

	/* driver returns -ENOMEM; hidinput_connect unwinds the hidinput. */
	input_free_unregistered(&s.first);
	CHECK(s.first.refs == 0 && !s.first.allocated);
	CHECK(s.first.release_calls == 1);

	/* Probe's cleanup is a no-op because data->input was never published. */
	draft_cleanup_failed_probe(&s);
	devres_release(&s);
	CHECK(s.first.release_calls == 1);
	CHECK(s.first.ff_destroy_calls == 0);
}

static void test_ff_create_failure_releases_extra_ref(void)
{
	struct sim s;

	sim_reset(&s);
	s.data_alive = true;
	s.report_allocated = true;
	input_alloc(&s.first);
	driver_input_get(&s.first);
	/* stadia_htchub_ff_create_memless() failed; no FF is published. */
	input_put(&s.first);
	CHECK(s.first.refs == 1);
	CHECK(!s.first.ff_alive);
	CHECK(!s.data_input_published);

	input_free_unregistered(&s.first);
	CHECK(s.first.refs == 0 && !s.first.allocated);
	CHECK(s.first.release_calls == 1);

	draft_cleanup_failed_probe(&s);
	devres_release(&s);
	CHECK(!s.report_allocated);
	CHECK(s.first.release_calls == 1);
	CHECK(s.first.ff_destroy_calls == 0);
}

static void test_hid_hw_start_fails_before_input_configured(void)
{
	struct sim s;

	sim_reset(&s);
	s.data_alive = true;
	/* ll_driver->start() failed: no input was allocated or published. */
	draft_cleanup_failed_probe(&s);
	CHECK(s.first.release_calls == 0);
	CHECK(s.first.ff_destroy_calls == 0);
	devres_release(&s);
	CHECK(!s.data_alive);
	CHECK(!s.first.allocated);
}

static void test_normal_remove_destroys_ff_once_and_drops_extra_ref(void)
{
	struct sim s;

	setup_first_input_configured(&s);
	sim_input_register_ok(&s.first);
	CHECK(s.first.refs == 2);
	CHECK(s.first.ff_alive);

	draft_remove(&s);
	CHECK(s.first.refs == 0);
	CHECK(!s.first.allocated);
	CHECK(!s.first.ff_alive);
	CHECK(s.first.release_calls == 1);
	CHECK(s.first.ff_destroy_calls == 1);
	CHECK(s.first.cancel_work_calls == 1);
	CHECK(s.stop_reports == 0);
	CHECK(s.data_alive);

	/* data is devres-owned by the HID device, released after remove. */
	devres_release(&s);
	CHECK(!s.data_alive);
	CHECK(s.first.ff_destroy_calls == 1);
}

static void test_cleanup_is_idempotent_after_first_publish_cleared(void)
{
	struct sim s;

	setup_first_input_configured(&s);
	setup_second_input_failure(&s);
	draft_cleanup_failed_probe(&s);
	CHECK(s.first.ff_destroy_calls == 1);
	CHECK(s.first.cancel_work_calls == 1);
	CHECK(s.first.release_calls == 1);

	draft_cleanup_failed_probe(&s);
	draft_cleanup_failed_probe(&s);
	CHECK(s.first.refs == 0);
	CHECK(s.first.release_calls == 1);
	CHECK(s.first.ff_destroy_calls == 1);
	CHECK(s.first.cancel_work_calls == 1);
	devres_release(&s);
}

int main(void)
{
	RUN(test_old_probe_leaks_input_and_ff);
	RUN(test_draft_probe_cleanup_releases_input_and_ff);
	RUN(test_old_probe_pending_work_survives_devres_free);
	RUN(test_draft_probe_cleanup_cancels_pending_work_before_devres);
	RUN(test_report_allocation_failure_releases_extra_ref);
	RUN(test_ff_create_failure_releases_extra_ref);
	RUN(test_hid_hw_start_fails_before_input_configured);
	RUN(test_normal_remove_destroys_ff_once_and_drops_extra_ref);
	RUN(test_cleanup_is_idempotent_after_first_publish_cleared);

	if (failures != 0) {
		fprintf(stderr, "TOTAL FAILURES: %u\n", failures);
		return 1;
	}
	printf("ALL PROBE OWNERSHIP MODEL TESTS PASSED\n");
	return 0;
}
