/*
 * Reproduce Android EventHub's gamepad vibrator sequence on an evdev node.
 *
 * Android 9 keeps one ff_effect slot per device, re-uploads into the same
 * effect id on every vibrate, sends EV_FF start/stop, and does not erase the
 * effect between vibrations. This helper does the same:
 *   - one FF_RUMBLE upload with id = -1
 *   - strong = weak = 0xc000, replay.length = 3000 ms (as EventHub uses)
 *   - N cycles of EVIOCSFF(same id) + EV_FF play + EV_FF stop
 *   - no EVIOCRMFF between cycles
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static void msleep(int ms)
{
	struct timespec ts;

	if (ms <= 0)
		return;
	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (long)(ms % 1000) * 1000000L;
	while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
		;
}

static int send_ff(int fd, int id, int value)
{
	struct input_event ev;
	ssize_t n;

	memset(&ev, 0, sizeof(ev));
	ev.type = EV_FF;
	ev.code = (__u16)id;
	ev.value = value;
	n = write(fd, &ev, sizeof(ev));
	if (n != (ssize_t)sizeof(ev)) {
		printf("write EV_FF id=%d value=%d failed n=%zd errno=%d (%s)\n",
		       id, value, n, errno, strerror(errno));
		fflush(stdout);
		return -1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *node = argc > 1 ? argv[1] : "/dev/input/event8";
	int cycles = argc > 2 ? atoi(argv[2]) : 4;
	int on_ms = argc > 3 ? atoi(argv[3]) : 700;
	int off_ms = argc > 4 ? atoi(argv[4]) : 400;
	struct ff_effect effect;
	int fd, id, i;

	if (cycles < 1) cycles = 1;
	fd = open(node, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "open %s: %s\n", node, strerror(errno));
		return 1;
	}

	memset(&effect, 0, sizeof(effect));
	effect.type = FF_RUMBLE;
	effect.id = -1;
	effect.u.rumble.strong_magnitude = 0xc000;
	effect.u.rumble.weak_magnitude = 0xc000;
	effect.replay.length = 3000;
	effect.replay.delay = 0;
	if (ioctl(fd, EVIOCSFF, &effect) < 0) {
		fprintf(stderr, "EVIOCSFF: %s\n", strerror(errno));
		close(fd);
		return 1;
	}
	id = effect.id;
	printf("uploaded id=%d strong=%u weak=%u replay.length=%u cycles=%d on=%dms off=%dms\n",
	       id, effect.u.rumble.strong_magnitude,
	       effect.u.rumble.weak_magnitude, effect.replay.length,
	       cycles, on_ms, off_ms);
	fflush(stdout);

	for (i = 1; i <= cycles; i++) {
		effect.id = id;
		if (ioctl(fd, EVIOCSFF, &effect) < 0) {
			printf("cycle %d update id=%d failed errno=%d (%s)\n",
			       i, id, errno, strerror(errno));
			fflush(stdout);
			continue;
		}
		printf("cycle %d start\n", i);
		fflush(stdout);
		send_ff(fd, id, 1);
		msleep(on_ms);
		printf("cycle %d stop\n", i);
		fflush(stdout);
		send_ff(fd, id, 0);
		msleep(off_ms);
	}

	close(fd);
	printf("done\n");
	return 0;
}
