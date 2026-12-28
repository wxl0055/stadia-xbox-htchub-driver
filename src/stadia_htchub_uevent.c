/*
 * stadia-htchub-uevent: event-driven rebind helper for the HTC 5G Hub.
 *
 * The stock 4.14 HID bus tries drivers in registration order.  hid-generic
 * is built in and registers before the out-of-tree stadia_htchub driver, so a
 * newly connected Xbox controller is claimed by hid-generic first.  This
 * daemon blocks on the kernel uevent netlink socket and, on the controller's
 * HID bind event, moves the device to stadia_htchub.  There is no timer or
 * polling.
 *
 * Build for the Hub (static AArch64 Linux userspace binary):
 *   aarch64-linux-gnu-gcc -O2 -static -s -Wall -Wextra \
 *       -o stadia-htchub-uevent stadia_htchub_uevent.c
 */

#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define HID_DEVICES_DIR "/sys/bus/hid/devices"
#define DRIVER_DIR "/sys/bus/hid/drivers/stadia_htchub"
#define DRIVER_NAME "stadia_htchub"
#define MATCH_PREFIX "0005:045E:0B13."
#ifndef LOCK_PATH
#define LOCK_PATH "/dev/stadia-htchub-uevent.lock"
#endif
/*
 * Compatibility lock with the frozen v1.3-test10 listener during migration.
 * The new listener holds both locks, so a manually started old listener and a
 * new listener cannot both pass their exclusive-lock checks.  The old name is
 * intentionally retained only for this cross-version exclusion.
 */
#ifndef LEGACY_LOCK_PATH
#define LEGACY_LOCK_PATH "/dev/xboxbt-uevent.lock"
#endif
/*
 * Migration guard: never start the new listener while the legacy HID driver
 * is still registered.  The normal Magisk path is handled by service.sh; this
 * check protects a manually started listener as well.
 */
#ifndef LEGACY_DRIVER_DIR
#define LEGACY_DRIVER_DIR "/sys/bus/hid/drivers/xboxbt"
#endif
#define UEVENT_BUF_SIZE 16384

static const char *ko_path;
static const char *busybox_path;
static int log_fd = -1;

enum lock_result {
    LOCK_RESULT_ACQUIRED = 0,
    LOCK_RESULT_BUSY = 1,
    LOCK_RESULT_ERROR = -1,
};

static void log_msg(const char *fmt, ...)
{
    char body[1024];
    char line[1280];
    char stamp[32];
    struct tm tm_now;
    time_t now;
    va_list ap;
    int n;

    if (log_fd < 0)
        return;

    now = time(NULL);
    if (localtime_r(&now, &tm_now) == NULL ||
        strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm_now) == 0)
        snprintf(stamp, sizeof(stamp), "unknown-time");

    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);

    n = snprintf(line, sizeof(line), "[%s] stadia-htchub-uevent: %s\n", stamp, body);
    if (n <= 0)
        return;
    if ((size_t)n >= sizeof(line))
        n = (int)sizeof(line) - 1;

    while (write(log_fd, line, (size_t)n) < 0 && errno == EINTR)
        ;
}

/*
 * Acquire one exclusive, non-blocking flock.  On failure the opened fd is
 * released before returning; callers must not perform any HID operation until
 * every required lock has been acquired.
 */
static int acquire_exclusive_lock(const char *path, int *lock_fd_out)
{
    int fd;
    int saved_errno;

    *lock_fd_out = -1;
    fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        saved_errno = errno;
        log_msg("cannot open lock %s: %s", path, strerror(saved_errno));
        return LOCK_RESULT_ERROR;
    }

    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        saved_errno = errno;
        if (saved_errno == EWOULDBLOCK) {
            log_msg("another listener is already running; exiting");
            close(fd);
            return LOCK_RESULT_BUSY;
        }
        log_msg("cannot lock %s: %s", path, strerror(saved_errno));
        close(fd);
        return LOCK_RESULT_ERROR;
    }

    *lock_fd_out = fd;
    return LOCK_RESULT_ACQUIRED;
}

static bool path_exists(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0;
}

static int read_current_driver(const char *id, char *driver, size_t driver_size)
{
    char link_path[256];
    char target[1024];
    char *slash;
    ssize_t len;

    if (driver_size == 0)
        return -1;
    driver[0] = '\0';

    snprintf(link_path, sizeof(link_path), "%s/%s/driver", HID_DEVICES_DIR, id);
    len = readlink(link_path, target, sizeof(target) - 1);
    if (len < 0) {
        if (errno == ENOENT || errno == ENOTDIR)
            return 0;
        return -1;
    }
    target[len] = '\0';

    slash = strrchr(target, '/');
    if (slash != NULL)
        slash++;
    else
        slash = target;

    if (strlen(slash) >= driver_size) {
        errno = ENAMETOOLONG;
        return -1;
    }
    strcpy(driver, slash);
    return 0;
}

static int write_sysfs(const char *path, const char *value)
{
    int fd;
    size_t len = strlen(value);
    ssize_t written;
    int saved_errno;

    fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;

    do {
        written = write(fd, value, len);
    } while (written < 0 && errno == EINTR);

    saved_errno = errno;
    if (written != (ssize_t)len) {
        if (written >= 0)
            saved_errno = EIO;
        close(fd);
        errno = saved_errno;
        return -1;
    }
    close(fd);
    return 0;
}

static int run_insmod(void)
{
    pid_t pid;
    int status;

    pid = fork();
    if (pid < 0) {
        log_msg("fork for insmod failed: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        if (log_fd >= 0) {
            dup2(log_fd, STDOUT_FILENO);
            dup2(log_fd, STDERR_FILENO);
        }
        execl(busybox_path, "busybox", "insmod", ko_path, (char *)NULL);
        _exit(127);
    }

    do {
        if (waitpid(pid, &status, 0) >= 0)
            break;
        if (errno != EINTR) {
            log_msg("waitpid for insmod failed: %s", strerror(errno));
            return -1;
        }
    } while (1);

    if (WIFEXITED(status)) {
        if (WEXITSTATUS(status) == 0)
            return 0;
        log_msg("insmod exited with status %d", WEXITSTATUS(status));
        return -1;
    }
    log_msg("insmod was terminated by a signal");
    return -1;
}

static void rebind_device(const char *id, const char *source)
{
    char dev_path[256];
    char driver[64];
    char previous_driver[64];
    char bind_path[256];
    char value[80];

    snprintf(dev_path, sizeof(dev_path), "%s/%s", HID_DEVICES_DIR, id);
    if (!path_exists(dev_path))
        return;
    if (read_current_driver(id, driver, sizeof(driver)) != 0) {
        log_msg("%s: cannot read current driver: %s", id, strerror(errno));
        return;
    }
    if (strcmp(driver, DRIVER_NAME) == 0)
        return;

    log_msg("%s: controller HID present (%s), current driver=%s", source, id,
            driver[0] != '\0' ? driver : "none");

    if (!path_exists(DRIVER_DIR)) {
        if (access(ko_path, R_OK) != 0) {
            log_msg("cannot read %s: %s", ko_path, strerror(errno));
            return;
        }
        log_msg("loading stadia_htchub.ko");
        if (run_insmod() != 0 || !path_exists(DRIVER_DIR)) {
            log_msg("stadia_htchub is not available; leaving controller on its current driver");
            return;
        }
        log_msg("stadia_htchub loaded");
    }

    if (!path_exists(dev_path))
        return;
    if (read_current_driver(id, previous_driver, sizeof(previous_driver)) != 0) {
        log_msg("%s: cannot re-read current driver: %s", id, strerror(errno));
        return;
    }
    if (strcmp(previous_driver, DRIVER_NAME) == 0)
        return;

    snprintf(value, sizeof(value), "%s\n", id);
    if (previous_driver[0] != '\0') {
        char unbind_path[256];

        snprintf(unbind_path, sizeof(unbind_path),
                 "/sys/bus/hid/drivers/%s/unbind", previous_driver);
        if (write_sysfs(unbind_path, value) != 0) {
            log_msg("cannot unbind %s from %s: %s", id, previous_driver,
                    strerror(errno));
            return;
        }
        log_msg("unbound %s from %s", id, previous_driver);
    }

    if (!path_exists(dev_path))
        return;

    snprintf(bind_path, sizeof(bind_path), "%s/bind", DRIVER_DIR);
    if (write_sysfs(bind_path, value) != 0) {
        int bind_errno = errno;

        log_msg("cannot bind %s to stadia_htchub: %s", id, strerror(bind_errno));
        if (previous_driver[0] != '\0' && path_exists(dev_path)) {
            char restore_path[256];

            snprintf(restore_path, sizeof(restore_path),
                     "/sys/bus/hid/drivers/%s/bind", previous_driver);
            if (write_sysfs(restore_path, value) == 0)
                log_msg("restored %s to %s", id, previous_driver);
            else
                log_msg("could not restore %s to %s: %s", id,
                        previous_driver, strerror(errno));
        }
        return;
    }

    log_msg("bound %s to stadia_htchub", id);
}

static void scan_existing_controllers(void)
{
    DIR *dir;
    struct dirent *entry;

    dir = opendir(HID_DEVICES_DIR);
    if (dir == NULL) {
        log_msg("cannot scan %s: %s", HID_DEVICES_DIR, strerror(errno));
        return;
    }
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, MATCH_PREFIX, strlen(MATCH_PREFIX)) == 0)
            rebind_device(entry->d_name, "startup scan");
    }
    closedir(dir);
}

static bool parse_controller_bind(const char *buf, size_t len, char *id,
                                  size_t id_size)
{
    const char *end = buf + len;
    const char *first_nul;
    const char *at;
    const char *devpath;
    const char *base;
    const char *p;
    size_t first_len;
    size_t path_len;
    size_t id_len;
    bool is_hid = false;
    static const char hid_subsystem[] = "SUBSYSTEM=hid";
    static const char bind_action[] = "bind";

    if (len == 0 || id_size == 0)
        return false;

    first_nul = memchr(buf, '\0', len);
    if (first_nul == NULL)
        return false;
    first_len = (size_t)(first_nul - buf);

    at = memchr(buf, '@', first_len);
    if (at == NULL || (size_t)(at - buf) != sizeof(bind_action) - 1 ||
        memcmp(buf, bind_action, sizeof(bind_action) - 1) != 0)
        return false;

    devpath = at + 1;
    path_len = first_len - (size_t)(devpath - buf);
    if (path_len == 0)
        return false;

    base = devpath + path_len;
    while (base > devpath && base[-1] != '/')
        base--;
    id_len = (size_t)(devpath + path_len - base);
    if (id_len <= strlen(MATCH_PREFIX) || id_len >= id_size ||
        strncmp(base, MATCH_PREFIX, strlen(MATCH_PREFIX)) != 0)
        return false;

    p = first_nul + 1;
    while (p < end) {
        const char *nul;
        size_t item_len;

        nul = memchr(p, '\0', (size_t)(end - p));
        if (nul == NULL)
            break;
        item_len = (size_t)(nul - p);
        if (item_len == 0)
            break;
        if (item_len == sizeof(hid_subsystem) - 1 &&
            memcmp(p, hid_subsystem, item_len) == 0)
            is_hid = true;
        p = nul + 1;
    }
    if (!is_hid)
        return false;

    memcpy(id, base, id_len);
    id[id_len] = '\0';
    return true;
}

static void handle_uevent(const char *buf, size_t len)
{
    char id[64];

    if (parse_controller_bind(buf, len, id, sizeof(id)))
        rebind_device(id, "HID bind event");
}

static int open_uevent_socket(void)
{
    int fd;
    int rcvbuf = 1024 * 1024;
    struct sockaddr_nl addr;

    fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd < 0)
        return -1;

    /* Best effort: a larger receive buffer avoids losing bind events during
     * an unrelated burst of kernel uevents. */
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = 1; /* kernel uevent multicast group */
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        int saved_errno = errno;

        close(fd);
        errno = saved_errno;
        return -1;
    }
    return fd;
}

int main(int argc, char **argv)
{
    int legacy_lock_fd = -1;
    int lock_fd = -1;
    int fd = -1;
    int lock_result;
    int status = 1;
    char buf[UEVENT_BUF_SIZE];

    if (argc < 3) {
        fprintf(stderr,
                "Usage: %s <stadia_htchub.ko> <log> [busybox-with-insmod]\n",
                argv[0]);
        return 2;
    }

    ko_path = argv[1];
    busybox_path = argc > 3 ? argv[3] : "/data/adb/magisk/busybox";

    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);

    log_fd = open(argv[2], O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (log_fd < 0) {
        fprintf(stderr, "cannot open log %s: %s\n", argv[2], strerror(errno));
        return 1;
    }

    /*
     * Lock order is fixed: legacy compatibility lock first, then the new
     * single-instance lock.  The frozen old listener only knows the legacy
     * path, so holding it prevents an old listener from starting while this
     * one is alive; conversely, if the old listener already holds it, this
     * instance exits normally without touching the primary lock or HID.
     */
    lock_result = acquire_exclusive_lock(LEGACY_LOCK_PATH, &legacy_lock_fd);
    if (lock_result != LOCK_RESULT_ACQUIRED) {
        if (lock_result == LOCK_RESULT_BUSY)
            status = 0;
        close(log_fd);
        return status;
    }

    lock_result = acquire_exclusive_lock(LOCK_PATH, &lock_fd);
    if (lock_result != LOCK_RESULT_ACQUIRED) {
        if (lock_result == LOCK_RESULT_BUSY)
            status = 0;
        close(legacy_lock_fd);
        close(log_fd);
        return status;
    }

    if (path_exists(LEGACY_DRIVER_DIR)) {
        log_msg("legacy driver xboxbt is still registered at %s; refusing to start",
                LEGACY_DRIVER_DIR);
        goto out;
    }

    if (access(ko_path, R_OK) != 0) {
        log_msg("cannot read %s: %s", ko_path, strerror(errno));
        goto out;
    }
    if (access(busybox_path, X_OK) != 0) {
        log_msg("cannot execute %s: %s", busybox_path, strerror(errno));
        goto out;
    }

    fd = open_uevent_socket();
    if (fd < 0) {
        log_msg("cannot open kernel uevent listener: %s", strerror(errno));
        goto out;
    }

    log_msg("listener started (pid=%ld)", (long)getpid());
    scan_existing_controllers();

    for (;;) {
        ssize_t len = recv(fd, buf, sizeof(buf), 0);

        if (len < 0) {
            if (errno == EINTR)
                continue;
            if (errno == ENOBUFS) {
                log_msg("kernel uevent receive buffer overrun; rescanning");
                scan_existing_controllers();
                continue;
            }
            log_msg("uevent read failed: %s; reopening listener",
                    strerror(errno));
            close(fd);
            sleep(2);
            fd = open_uevent_socket();
            if (fd < 0) {
                log_msg("cannot reopen kernel uevent listener: %s",
                        strerror(errno));
                break;
            }
            scan_existing_controllers();
            continue;
        }
        handle_uevent(buf, (size_t)len);
    }

out:
    if (fd >= 0)
        close(fd);
    if (lock_fd >= 0)
        close(lock_fd);
    if (legacy_lock_fd >= 0)
        close(legacy_lock_fd);
    close(log_fd);
    return status;
}
