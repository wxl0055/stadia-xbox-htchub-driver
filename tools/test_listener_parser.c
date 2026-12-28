/*
 * Host-side parser tests for stadia_htchub-uevent.
 *
 * Build/run on the Linux builder:
 *   gcc -O2 -Wall -Wextra -o /tmp/test-listener-parser test_listener_parser.c
 *   /tmp/test-listener-parser
 */

#define main stadia_htchub_listener_main
#include "../src/stadia_htchub_uevent.c"
#undef main

#include <assert.h>

static size_t make_event(char *buf, size_t size, const char *header,
                         const char *const *env, size_t env_count)
{
    size_t used = 0;
    size_t n;

    n = strlen(header) + 1;
    assert(used + n <= size);
    memcpy(buf + used, header, n);
    used += n;
    for (size_t i = 0; i < env_count; i++) {
        n = strlen(env[i]) + 1;
        assert(used + n <= size);
        memcpy(buf + used, env[i], n);
        used += n;
    }
    assert(used < size);
    buf[used++] = '\0';
    return used;
}

static void expect_match(const char *header, const char *const *env,
                         size_t env_count, bool expected,
                         const char *expected_id)
{
    char buf[1024];
    char id[64];
    size_t len = make_event(buf, sizeof(buf), header, env, env_count);
    bool matched = parse_controller_bind(buf, len, id, sizeof(id));

    assert(matched == expected);
    if (matched && expected_id != NULL)
        assert(strcmp(id, expected_id) == 0);
}

int main(void)
{
    const char *const hid_env[] = {
        "SUBSYSTEM=hid",
        "HID_ID=0005:0000045E:00000B13",
        "HID_NAME=XboxTZ86-b9f7",
        "HID_UNIQ=F7:B9:5F:F4:F3:FF",
        "MODALIAS=hid:b0005g0001v0000045Ep00000B13",
    };
    const char *const input_env[] = {
        "SUBSYSTEM=input",
        "HID_ID=0005:0000045E:00000B13",
    };
    const char *const no_subsystem_env[] = {
        "HID_ID=0005:0000045E:00000B13",
    };

    expect_match("bind@/devices/virtual/hid/0005:045E:0B13.0001", hid_env,
                 sizeof(hid_env) / sizeof(hid_env[0]), true,
                 "0005:045E:0B13.0001");
    expect_match("add@/devices/virtual/hid/0005:045E:0B13.0001", hid_env,
                 sizeof(hid_env) / sizeof(hid_env[0]), false, NULL);
    expect_match("unbind@/devices/virtual/hid/0005:045E:0B13.0001", hid_env,
                 sizeof(hid_env) / sizeof(hid_env[0]), false, NULL);
    expect_match("bind@/devices/virtual/hid/0005:045E:0B13.0001", input_env,
                 sizeof(input_env) / sizeof(input_env[0]), false, NULL);
    expect_match("bind@/devices/virtual/hid/0005:045E:0B13.0001",
                 no_subsystem_env,
                 sizeof(no_subsystem_env) / sizeof(no_subsystem_env[0]), false,
                 NULL);
    expect_match("bind@/devices/virtual/hid/0005:045E:0B12.0001", hid_env,
                 sizeof(hid_env) / sizeof(hid_env[0]), false, NULL);
    expect_match("bind@/devices/virtual/hid/0005:045E:0B13", hid_env,
                 sizeof(hid_env) / sizeof(hid_env[0]), false, NULL);
    expect_match("bind@/devices/virtual/hid/0005:045E:0B13.0002", hid_env,
                 sizeof(hid_env) / sizeof(hid_env[0]), true,
                 "0005:045E:0B13.0002");

    {
        const char *truncated = "bind@/devices/x/0005:045E:0B13.0001";
        char buf[128];
        char id[64];

        memset(buf, 'X', sizeof(buf));
        memcpy(buf, truncated, strlen(truncated));
        assert(!parse_controller_bind(buf, strlen(truncated), id, sizeof(id)));
    }

    puts("listener parser tests passed");
    return 0;
}
