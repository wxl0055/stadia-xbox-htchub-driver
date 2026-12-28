/*
 * Host-only tests of the production listener lock implementation.
 *
 * The test includes the real source and intercepts flock() with
 * -Wl,--wrap=flock.  It does not create a device, load a module, or run on
 * Android.
 */

#define main stadia_htchub_application_main
#include "../../src/stadia_htchub_uevent.c"
#undef main

#include <assert.h>
#include <sys/wait.h>

static int simulated_flock_errno;

int __real_flock(int fd, int operation);

int __wrap_flock(int fd, int operation)
{
    if (simulated_flock_errno != 0) {
        errno = simulated_flock_errno;
        return -1;
    }
    return __real_flock(fd, operation);
}

static char test_dir[256];
static char lock_path[512];
static char legacy_path[512];
static char log_path[512];

static void reset_log(void)
{
    if (log_fd >= 0)
        close(log_fd);
    log_fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    assert(log_fd >= 0);
}

static void read_log(char *buffer, size_t size)
{
    ssize_t got;
    int fd;

    assert(size > 0);
    fd = open(log_path, O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    got = read(fd, buffer, size - 1);
    assert(got >= 0);
    buffer[got] = '\0';
    close(fd);
}

static void assert_log_contains(const char *expected)
{
    char buffer[8192];

    read_log(buffer, sizeof(buffer));
    if (strstr(buffer, expected) == NULL) {
        fprintf(stderr, "log did not contain %s:\n%s\n", expected, buffer);
        abort();
    }
}

static int child_try_lock(const char *path)
{
    pid_t pid;
    int status;
    int fd = -1;
    int result;

    pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        result = acquire_exclusive_lock(path, &fd);
        if (fd >= 0)
            close(fd);
        _exit(result == LOCK_RESULT_ACQUIRED ? 0 :
              result == LOCK_RESULT_BUSY ? 2 : 3);
    }
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void test_acquire_and_contention(void)
{
    struct stat st;
    int fd = -1;

    reset_log();
    assert(acquire_exclusive_lock(lock_path, &fd) == LOCK_RESULT_ACQUIRED);
    assert(fd >= 0);
    assert(fstat(fd, &st) == 0);
    assert((st.st_mode & 0777) == 0600);

    assert(child_try_lock(lock_path) == 2);
    assert_log_contains("another listener is already running; exiting");
    close(fd);

    assert(child_try_lock(lock_path) == 0);
    assert(acquire_exclusive_lock(lock_path, &fd) == LOCK_RESULT_ACQUIRED);
    close(fd);
}

static void test_dual_lock_compatibility(void)
{
    int primary_fd = -1;
    int legacy_fd = -1;

    reset_log();
    assert(acquire_exclusive_lock(legacy_path, &legacy_fd) ==
           LOCK_RESULT_ACQUIRED);
    assert(acquire_exclusive_lock(lock_path, &primary_fd) ==
           LOCK_RESULT_ACQUIRED);
    assert(child_try_lock(legacy_path) == 2);
    assert(child_try_lock(lock_path) == 2);
    close(primary_fd);
    close(legacy_fd);

    assert(acquire_exclusive_lock(lock_path, &primary_fd) ==
           LOCK_RESULT_ACQUIRED);
    assert(acquire_exclusive_lock(legacy_path, &legacy_fd) ==
           LOCK_RESULT_ACQUIRED);
    close(legacy_fd);
    close(primary_fd);
}

static void test_open_failure(void)
{
    char missing_dir[512];
    char missing_path[640];
    int fd = 123;

    snprintf(missing_dir, sizeof(missing_dir), "%s/missing", test_dir);
    snprintf(missing_path, sizeof(missing_path), "%s/lock", missing_dir);
    reset_log();
    assert(acquire_exclusive_lock(missing_path, &fd) == LOCK_RESULT_ERROR);
    assert(fd == -1);
    assert_log_contains("cannot open lock ");
    assert_log_contains("No such file or directory");
}

static void test_flock_abnormal_error(void)
{
    static const int errors[] = { ENOLCK, EIO };
    size_t i;

    for (i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        int fd = 123;

        reset_log();
        simulated_flock_errno = errors[i];
        assert(acquire_exclusive_lock(lock_path, &fd) == LOCK_RESULT_ERROR);
        simulated_flock_errno = 0;
        assert(fd == -1);
        assert_log_contains("cannot lock ");
        assert_log_contains(strerror(errors[i]));
        assert_log_contains("cannot lock ");

        /* The failed fd must have been closed and must not hold a lock. */
        assert(acquire_exclusive_lock(lock_path, &fd) == LOCK_RESULT_ACQUIRED);
        close(fd);
    }
}

static void test_normal_and_abnormal_exit_release(void)
{
    int fd = -1;
    int pipefd[2];
    pid_t pid;
    int status;
    char byte;

    reset_log();
    pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        int child_fd = -1;

        if (acquire_exclusive_lock(lock_path, &child_fd) !=
            LOCK_RESULT_ACQUIRED)
            _exit(4);
        _exit(0);
    }
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    assert(acquire_exclusive_lock(lock_path, &fd) == LOCK_RESULT_ACQUIRED);
    close(fd);

    assert(pipe(pipefd) == 0);
    pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        int child_fd = -1;

        close(pipefd[0]);
        if (acquire_exclusive_lock(lock_path, &child_fd) !=
            LOCK_RESULT_ACQUIRED)
            _exit(5);
        if (write(pipefd[1], "x", 1) != 1)
            _exit(6);
        close(pipefd[1]);
        for (;;)
            pause();
    }
    close(pipefd[1]);
    assert(read(pipefd[0], &byte, 1) == 1);
    close(pipefd[0]);
    assert(child_try_lock(lock_path) == 2);
    assert(kill(pid, SIGKILL) == 0);
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    assert(acquire_exclusive_lock(lock_path, &fd) == LOCK_RESULT_ACQUIRED);
    close(fd);
}

int main(void)
{
    int fd = -1;

    snprintf(test_dir, sizeof(test_dir), "/tmp/stadia-listener-lock-XXXXXX");
    assert(mkdtemp(test_dir) != NULL);
    snprintf(lock_path, sizeof(lock_path), "%s/primary.lock", test_dir);
    snprintf(legacy_path, sizeof(legacy_path), "%s/legacy.lock", test_dir);
    snprintf(log_path, sizeof(log_path), "%s/listener.log", test_dir);

    test_acquire_and_contention();
    test_dual_lock_compatibility();
    test_open_failure();
    test_flock_abnormal_error();
    test_normal_and_abnormal_exit_release();

    if (log_fd >= 0)
        close(log_fd);
    (void)fd;
    assert(unlink(lock_path) == 0);
    assert(unlink(legacy_path) == 0);
    assert(unlink(log_path) == 0);
    assert(rmdir(test_dir) == 0);

    puts("listener lock tests passed");
    return 0;
}
