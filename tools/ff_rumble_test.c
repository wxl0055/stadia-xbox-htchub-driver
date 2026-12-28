/*
 * Standalone evdev force-feedback test for the HTC 5G Hub.
 *
 * Usage:
 *   ff_rumble_test <event-node> [strong 0..65535] [weak 0..65535]
 *                   [duration-ms]
 *
 * It uploads one FF_RUMBLE effect, plays it, stops it, and erases it.
 * Intended to run as root after stadia_htchub.ko has been bound to the controller.
 */

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static unsigned long parse_u32(const char *s, unsigned long max,
			       const char *what)
{
	char *end = NULL;
	unsigned long value;

	errno = 0;
	value = strtoul(s, &end, 0);
	if (errno || !end || *end != '\0' || value > max) {
		fprintf(stderr, "invalid %s: %s (max %lu)\n", what, s, max);
		exit(2);
	}
	return value;
}

int main(int argc, char **argv)
{
	struct ff_effect effect;
	struct input_event event;
	unsigned long strong = 65535;
	unsigned long weak = 65535;
	unsigned long duration = 1000;
	const char *node;
	int fd;

	if (argc < 2 || argc > 5) {
		fprintf(stderr,
			"usage: %s <event-node> [strong 0..65535] "
			"[weak 0..65535] [duration-ms]\n",
			argv[0]);
		return 2;
	}

	node = argv[1];
	if (argc >= 3)
		strong = parse_u32(argv[2], 65535, "strong");
	if (argc >= 4)
		weak = parse_u32(argv[3], 65535, "weak");
	if (argc >= 5)
		duration = parse_u32(argv[4], 60000, "duration");
	if (duration == 0)
		duration = 1;

	fd = open(node, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", node, strerror(errno));
		return 1;
	}

	memset(&effect, 0, sizeof(effect));
	effect.type = FF_RUMBLE;
	effect.id = -1;
	effect.replay.length = (__u16)duration;
	effect.replay.delay = 0;
	effect.u.rumble.strong_magnitude = (__u16)strong;
	effect.u.rumble.weak_magnitude = (__u16)weak;

	if (ioctl(fd, EVIOCSFF, &effect) < 0) {
		fprintf(stderr, "EVIOCSFF %s: %s\n", node, strerror(errno));
		close(fd);
		return 1;
	}

	printf("effect id=%d strong=%lu weak=%lu duration=%lums\n",
	       effect.id, strong, weak, duration);

	memset(&event, 0, sizeof(event));
	event.type = EV_FF;
	event.code = effect.id;
	event.value = 1;
	if (write(fd, &event, sizeof(event)) != sizeof(event)) {
		fprintf(stderr, "start write: %s\n", strerror(errno));
		ioctl(fd, EVIOCRMFF, effect.id);
		close(fd);
		return 1;
	}

	usleep(duration * 1000);

	event.value = 0;
	if (write(fd, &event, sizeof(event)) != sizeof(event))
		fprintf(stderr, "stop write: %s\n", strerror(errno));

	ioctl(fd, EVIOCRMFF, effect.id);
	close(fd);
	printf("done\n");
	return 0;
}
