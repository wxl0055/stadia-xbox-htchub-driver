/*
 * Xbox Bluetooth rumble support for HTC 5G Hub (Android 9, kernel 4.14.83).
 *
 * The stock HTC hid-microsoft driver predates the Xbox Series controller and
 * has no force-feedback implementation. This driver binds only 045e:0b13 and
 * sends the standard nine-byte Bluetooth Xbox rumble report (report ID 3).
 *
 * It is intentionally narrow: one Bluetooth device ID, two motors, no
 * trigger rumble, no audio, and no report-descriptor rewriting.
 */

#include <linux/device.h>
#include <linux/hid.h>
#include <linux/input.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>

#define XBOXBT_VENDOR_ID		0x045e
#define XBOXBT_PRODUCT_ID		0x0b13

#define XBOXBT_FF_REPORT_ID		0x03
#define XBOXBT_FF_ENABLE_WEAK		BIT(0)
#define XBOXBT_FF_ENABLE_STRONG		BIT(1)

/*
 * Standard Bluetooth Xbox output report, report ID 3, nine bytes:
 *   [id, enable, lt, rt, strong, weak, duration, start_delay, loop]
 * The two trigger fields are left at zero.
 */
struct xboxbt_ff_report {
	__u8 report_id;
	__u8 enable;
	__u8 magnitude[4];
	__u8 duration_10ms;
	__u8 start_delay_10ms;
	__u8 loop_count;
} __packed;

struct xboxbt_data {
	struct hid_device *hdev;
	struct input_dev *input;
	struct work_struct ff_worker;
	/*
	 * All fields below are protected by lock.
	 *
	 * requested_* is the latest FF request, not necessarily on the wire.
	 * host_last_submitted_* is only the last report successfully submitted
	 * to HID core; it is not an acknowledgement from the controller.
	 * output_may_be_active is deliberately conservative: a failed submit of a
	 * nonzero report keeps it true until a zero report is successfully
	 * submitted.
	 */
	__u8 requested_strong;
	__u8 requested_weak;
	__u8 host_last_submitted_strong;
	__u8 host_last_submitted_weak;
	struct xboxbt_ff_report *report;
	spinlock_t lock;
	bool output_may_be_active;
	bool dirty;
	bool stopping;
};

/*
 * Declared here because the HTC kernel has CONFIG_INPUT_FF_MEMLESS=n.
 * The implementation is linked into this module from ff-memless.c.
 */
int xboxbt_ff_create_memless(struct input_dev *dev, void *data,
		int (*play_effect)(struct input_dev *, void *,
				   struct ff_effect *));

/*
 * Submit one report to HID core. Return 0 when HID core accepted the host-side
 * submission, not when the Bluetooth controller confirmed motor execution.
 */
static int xboxbt_send_ff(struct xboxbt_data *data, __u8 strong, __u8 weak)
{
	struct xboxbt_ff_report *report = data->report;
	int ret;

	memset(report, 0, sizeof(*report));
	report->report_id = XBOXBT_FF_REPORT_ID;
	report->enable = XBOXBT_FF_ENABLE_WEAK |
			 XBOXBT_FF_ENABLE_STRONG;
	report->magnitude[2] = strong;
	report->magnitude[3] = weak;
	report->duration_10ms = 0xff;
	report->start_delay_10ms = 0;
	report->loop_count = 0xff;

	ret = hid_hw_output_report(data->hdev, (__u8 *)report,
				   sizeof(*report));
	if (ret < 0) {
		hid_warn(data->hdev, "failed to send rumble report: %d\n", ret);
		return ret;
	}
	return 0;
}

static void xboxbt_ff_worker(struct work_struct *work)
{
	struct xboxbt_data *data = container_of(work, struct xboxbt_data,
						ff_worker);
	unsigned long flags;

	for (;;) {
		__u8 strong, weak;
		int ret;

		spin_lock_irqsave(&data->lock, flags);
		if (data->stopping || !data->dirty) {
			spin_unlock_irqrestore(&data->lock, flags);
			return;
		}

		strong = data->requested_strong;
		weak = data->requested_weak;
		data->dirty = false;
		if (strong || weak)
			data->output_may_be_active = true;
		spin_unlock_irqrestore(&data->lock, flags);

		ret = xboxbt_send_ff(data, strong, weak);

		spin_lock_irqsave(&data->lock, flags);
		if (ret >= 0) {
			data->host_last_submitted_strong = strong;
			data->host_last_submitted_weak = weak;
			data->output_may_be_active = strong || weak;
		}
		spin_unlock_irqrestore(&data->lock, flags);
	}
}

static int xboxbt_play_effect(struct input_dev *dev, void *data,
			      struct ff_effect *effect)
{
	struct hid_device *hdev;
	struct xboxbt_data *xboxbt;
	unsigned long flags;

	(void)data;

	if (effect->type != FF_RUMBLE)
		return 0;

	hdev = input_get_drvdata(dev);
	if (!hdev)
		return 0;

	xboxbt = hid_get_drvdata(hdev);
	if (!xboxbt)
		return 0;

	spin_lock_irqsave(&xboxbt->lock, flags);
	if (xboxbt->stopping) {
		spin_unlock_irqrestore(&xboxbt->lock, flags);
		return 0;
	}

	/* The Bluetooth report uses 0..100 for each motor. */
	xboxbt->requested_strong =
		(u32)effect->u.rumble.strong_magnitude * 100 / U16_MAX;
	xboxbt->requested_weak =
		(u32)effect->u.rumble.weak_magnitude * 100 / U16_MAX;
	xboxbt->dirty = true;

	schedule_work(&xboxbt->ff_worker);
	spin_unlock_irqrestore(&xboxbt->lock, flags);
	return 0;
}

static int xboxbt_input_configured(struct hid_device *hdev,
				   struct hid_input *hidinput)
{
	struct xboxbt_data *data = hid_get_drvdata(hdev);
	struct input_dev *input = hidinput->input;
	struct xboxbt_ff_report *report;
	int ret;

	if (!data || data->input)
		return 0;

	if (list_first_entry(&hdev->inputs, struct hid_input, list) !=
	    hidinput)
		return 0;

	data->hdev = hdev;
	input_get_device(input);
	report = devm_kzalloc(&hdev->dev, sizeof(*report), GFP_KERNEL);
	if (!report) {
		input_put_device(input);
		return -ENOMEM;
	}

	spin_lock_init(&data->lock);
	INIT_WORK(&data->ff_worker, xboxbt_ff_worker);

	input_set_capability(input, EV_FF, FF_RUMBLE);
	/*
	 * The old ff-memless helper frees the data pointer passed to it in its
	 * destroy callback. Pass NULL and retrieve our HID data from the HID
	 * device instead, so the driver's lifetime stays owned by devres.
	 */
	ret = xboxbt_ff_create_memless(input, NULL, xboxbt_play_effect);
	if (ret) {
		input_put_device(input);
		return ret;
	}

	/*
	 * Publish the extra reference and the FF object only after both are
	 * fully initialized. data->input non-NULL means this driver owns both.
	 */
	data->report = report;
	data->input = input;
	hid_info(hdev, "Xbox Bluetooth rumble enabled\n");
	return 0;
}

/*
 * HID core already unwound failed hidinput devices inside hidinput_connect()
 * and hid_hw_start() already stopped the low-level device on failure. Do not
 * repeat hid_hw_stop()/hid_disconnect() here. The extra input reference keeps
 * the input device alive after that unwind, so destroy its FF state while this
 * module is still loaded and then drop the reference.
 */
static void xboxbt_cleanup_failed_probe(struct xboxbt_data *data)
{
	struct input_dev *input;
	unsigned long flags;

	if (!data || !data->input)
		return;

	spin_lock_irqsave(&data->lock, flags);
	data->stopping = true;
	data->requested_strong = 0;
	data->requested_weak = 0;
	data->dirty = false;
	spin_unlock_irqrestore(&data->lock, flags);

	cancel_work_sync(&data->ff_worker);

	input = data->input;
	data->input = NULL;
	data->report = NULL;
	input_ff_destroy(input);
	input_put_device(input);
}

static int xboxbt_probe(struct hid_device *hdev,
			const struct hid_device_id *id)
{
	struct xboxbt_data *data;
	int ret;

	data = devm_kzalloc(&hdev->dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	hid_set_drvdata(hdev, data);

	ret = hid_parse(hdev);
	if (ret) {
		hid_err(hdev, "parse failed: %d\n", ret);
		return ret;
	}

	ret = hid_hw_start(hdev, HID_CONNECT_DEFAULT);
	if (ret) {
		xboxbt_cleanup_failed_probe(data);
		hid_err(hdev, "hw start failed: %d\n", ret);
		return ret;
	}

	return 0;
}

static void xboxbt_remove(struct hid_device *hdev)
{
	struct xboxbt_data *data = hid_get_drvdata(hdev);
	unsigned long flags;
	bool send_stop = false;

	if (data) {
		spin_lock_irqsave(&data->lock, flags);
		data->stopping = true;
		send_stop = data->requested_strong || data->requested_weak;
		data->requested_strong = 0;
		data->requested_weak = 0;
		data->dirty = false;
		spin_unlock_irqrestore(&data->lock, flags);
	}

	if (data && data->input && data->report) {
		cancel_work_sync(&data->ff_worker);

		/*
		 * A request may have been zeroed before the worker submitted it.
		 * Re-read the committed state after cancel_work_sync() has waited
		 * for any in-flight submit. output_may_be_active is true after a
		 * nonzero attempt even if that submit returned an error, and stays
		 * true after a failed zero submit. Only a truly idle driver skips
		 * the stop report, preserving the test10 host-reboot behavior.
		 */
		spin_lock_irqsave(&data->lock, flags);
		send_stop = send_stop || data->output_may_be_active ||
			    data->host_last_submitted_strong ||
			    data->host_last_submitted_weak;
		spin_unlock_irqrestore(&data->lock, flags);

		/*
		 * hid-generic sends no output report on remove. Avoid an
		 * extra zero-magnitude report when the motors are already
		 * idle; an active rumble still gets its normal stop report.
		 */
		hid_info(hdev, "remove: send stop report=%d\n", send_stop);
		if (send_stop) {
			int ret = xboxbt_send_ff(data, 0, 0);

			if (ret >= 0) {
				spin_lock_irqsave(&data->lock, flags);
				data->host_last_submitted_strong = 0;
				data->host_last_submitted_weak = 0;
				data->output_may_be_active = false;
				spin_unlock_irqrestore(&data->lock, flags);
			}
		}
	}

	hid_hw_stop(hdev);

	/*
	 * HTC's 4.14 input core only calls input_ff_destroy() from
	 * input_dev_release(), which can run after this module is unloaded
	 * and then calls into unmapped module code. The upstream fix calls
	 * input_ff_destroy() synchronously during input unregistration.
	 * Hid hw_stop() has already unregistered and disconnected the input
	 * device; our extra reference keeps it alive long enough to do the
	 * FF teardown here while this module is still loaded.
	 */
	if (data && data->input) {
		input_ff_destroy(data->input);
		input_put_device(data->input);
		data->input = NULL;
	}
}

static const struct hid_device_id xboxbt_devices[] = {
	{ HID_BLUETOOTH_DEVICE(XBOXBT_VENDOR_ID, XBOXBT_PRODUCT_ID) },
	{ }
};
MODULE_DEVICE_TABLE(hid, xboxbt_devices);

static struct hid_driver xboxbt_driver = {
	.name = "xboxbt",
	.id_table = xboxbt_devices,
	.probe = xboxbt_probe,
	.remove = xboxbt_remove,
	.input_configured = xboxbt_input_configured,
};

#ifdef XBOXBT_DIAG
/*
 * Diagnostic build only. This keeps the real driver code but logs around
 * hid_register_driver(), so an insmod failure can be attributed to the
 * loader or to driver registration.
 */
static int __init xboxbt_diag_init(void)
{
	int ret;

	pr_info("xboxbt: DIAG init entered hid_register_driver\n");
	ret = hid_register_driver(&xboxbt_driver);
	pr_info("xboxbt: DIAG hid_register_driver returned %d\n", ret);
	return ret;
}

static void __exit xboxbt_diag_exit(void)
{
	pr_info("xboxbt: DIAG exit entered hid_unregister_driver\n");
	hid_unregister_driver(&xboxbt_driver);
	pr_info("xboxbt: DIAG exit finished\n");
}

module_init(xboxbt_diag_init);
module_exit(xboxbt_diag_exit);
#else
module_hid_driver(xboxbt_driver);
#endif

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Local HTC 5G Hub adaptation");
MODULE_DESCRIPTION("Bluetooth Xbox 045e:0b13 rumble driver for HTC 4.14.83");
