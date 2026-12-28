/*
 * Host-only linker wrapper for the production listener's flock() calls.
 * Environment variables are used only by tests/listener/run_listener_tests.sh.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <stdlib.h>

int __real_flock(int fd, int operation);

int __wrap_flock(int fd, int operation)
{
    static long call_count;
    const char *fail_at_text = getenv("STADIA_TEST_FLOCK_FAIL_AT");
    const char *errno_text = getenv("STADIA_TEST_FLOCK_ERRNO");
    long fail_at = fail_at_text ? strtol(fail_at_text, NULL, 10) : 0;

    call_count++;
    if (fail_at > 0 && call_count == fail_at) {
        int value = errno_text ? (int)strtol(errno_text, NULL, 10) : ENOLCK;

        errno = value > 0 ? value : ENOLCK;
        return -1;
    }
    return __real_flock(fd, operation);
}
