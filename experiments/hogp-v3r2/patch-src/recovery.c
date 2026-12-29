typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef __UINTPTR_TYPE__ uptr;

/* Addresses resolved by the patch linker script. */
extern void *find_dev_conn(u16) asm("_Z32bta_hh_le_find_dev_cb_by_conn_idt");
extern void *find_dev_bda(const void *) asm("_Z28bta_hh_le_find_dev_cb_by_bdaRK10RawAddress");
extern void srvc_search_cmpl(void *) asm("_Z26bta_hh_le_srvc_search_cmplP22tBTA_GATTC_SEARCH_CMPL");
extern void dereg_input_notif(void *) asm("_Z32bta_hh_le_deregister_input_notifP14tBTA_HH_DEV_CB");
extern void osi_free_reset(void *) asm("_Z18osi_free_and_resetPPv");
extern u8 gatt_reg_notif(u8, const void *, u16) asm("_Z34BTA_GATTC_RegisterForNotificationshRK10RawAddresst");
extern u8 gatt_dereg_notif(u8, const void *, u16) asm("_Z36BTA_GATTC_DeregisterForNotificationshRK10RawAddresst");
extern void *gattc_find_srcb(const void *) asm("_Z19bta_gattc_find_srcbRK10RawAddress");
extern const void *gattc_get_services(u16) asm("_Z21BTA_GATTC_GetServicest");
extern void *find_clcb(u16) asm("R_FIND_CLCB");
extern _Bool gatt_live(u8, const void *, u16 *, u8) asm("R_GATT_LIVE");
extern void *alarm_new(const char *) asm("R_ALARM_NEW");
extern void alarm_on_bta(void *, u64, void (*)(void *), void *) asm("R_ALARM_SET");
extern u64 boottime_ms(void) asm("R_BOOTTIME");
extern void native_search(void *, void *) asm("R_NATIVE_SEARCH");
extern void native_close(u16) asm("R_NATIVE_CLOSE");
extern void native_gatt_event(void *, u16, void *) asm("R_GATT_EVENT");
extern const u8 hogp_pending_map[] asm("R_PENDING_MAP");
extern const u8 hogp_executing_set[] asm("R_EXECUTING_SET");
extern _Bool att_inflight(u16) asm("R_ATT_ACTIVE");
struct uuid128 { u64 first, last; };
extern struct uuid128 uuid16(u16) asm("R_UUID16");
extern _Bool uuid_equal(const void *, const struct uuid128 *) asm("R_UUID_EQ");
extern void trace_log(u32, const char *, ...) asm("R_TRACE");
extern void hh_gatt_cb(void) asm("R_HH_GATT_CB");
extern const void *list_begin(const void *) asm("R_LIST_BEGIN");
extern const void *list_end(const void *) asm("R_LIST_END");
extern const void *list_next(const void *) asm("R_LIST_NEXT");
extern const void *list_node(const void *) asm("R_LIST_NODE");

/* One tested bonded controller only; keep all other v3 behavior unchanged. */
struct reconnect_state {
  void *pcb, *alarm;
  u64 epoch, wake_at, expires_at;
  const void *cache, *srcb;
  u64 generation;
  u16 conn;
  u8 phase;
};
_Static_assert(__builtin_offsetof(struct reconnect_state, generation) == 56, "assembly generation offset");
_Static_assert(sizeof(struct reconnect_state) <= 128, "reserved reconnect state");
extern struct reconnect_state reconnect asm("reconnect_state_slot");

extern volatile u8 rec_dev_table[] asm("rec_dev_table");
extern volatile u8 rec_srv_table[] asm("rec_srv_table");
extern u8 * volatile hh_cb_ptr_slot asm("hh_cb_ptr_slot");

#define OFF_HAPP 32U
#define OFF_MODE 52U
#define OFF_STATE 53U
#define OFF_DISC 54U
#define OFF_STATUS 55U
#define OFF_HIDSVC 0x40U
#define OFF_RPT 0x42U
#define OFF_RPT_MAP 0x138U
#define OFF_CONN_ID 344U
#define OFF_CUR_SRVC 347U
#define OFF_CLT_CFG 348U
#define HID_SVC_SIZE 0x118U
#define RPT_SIZE 12U
#define RPT_MAX 20U
#define TBL_ENTRIES 32
#define TBL_SIZE 16U
#define HH_CONN_ST 3U
#define HH_REPORT_MODE 0U
#define HH_BOOT_MODE 1U
#define BTA_TRANSPORT_LE 2U

static inline u8 rd8(const void *p, u32 o) {
  return *(const volatile u8 *)((const volatile u8 *)p + o);
}
static inline u16 rd16(const void *p, u32 o) {
  return *(const volatile u16 *)((const volatile u8 *)p + o);
}
static inline u64 rd64(const void *p, u32 o) {
  return *(const volatile u64 *)((const volatile u8 *)p + o);
}
static inline void wr8(void *p, u32 o, u8 v) {
  *(volatile u8 *)((u8 *)p + o) = v;
}
static inline void wr16(void *p, u32 o, u16 v) {
  *(volatile u16 *)((u8 *)p + o) = v;
}
static inline void wr64(void *p, u32 o, u64 v) {
  *(volatile u64 *)((u8 *)p + o) = v;
}

static int srv_find(void *srcb, int consume) {
  volatile u8 *e = rec_srv_table;
  for (int i = 0; i < TBL_ENTRIES; i++, e += TBL_SIZE) {
    u64 d = rd64((const void *)e, 0);
    if (d == 0) return 0;
    if (d != (u64)(uptr)srcb) continue;
    /* A server slot pointer can be reused after a disconnect. The pending bit
     * is valid only for the Bluetooth address recorded with the indication. */
    for (int j = 0; j < 6; j++) {
      if (rd8((const void *)e, (u32)(10 + j)) != rd8(srcb, (u32)(1 + j))) {
        wr8((void *)e, 8, 0);
        return 0;
      }
    }
    if (rd8((const void *)e, 8) == 0) return 0;
    if (consume) wr8((void *)e, 8, 0);
    return 1;
  }
  return 0;
}

static void srv_clear(void *srcb) {
  volatile u8 *e = rec_srv_table;
  for (int i = 0; i < TBL_ENTRIES; i++, e += TBL_SIZE) {
    u64 d = rd64((const void *)e, 0);
    if (d == 0) return;
    if (d == (u64)(uptr)srcb) {
      wr8((void *)e, 8, 0);
      return;
    }
  }
}

static volatile u8 *dev_entry(void *p, int create) {
  volatile u8 *e = rec_dev_table;
  for (int i = 0; i < TBL_ENTRIES; i++, e += TBL_SIZE) {
    u64 d = rd64((const void *)e, 0);
    if (d == 0) {
      if (!create) return (volatile u8 *)0;
      wr64((void *)e, 0, (u64)(uptr)p);
      return e;
    }
    if (d == (u64)(uptr)p) return e;
  }
  return (volatile u8 *)0;
}

__attribute__((noinline)) int recovery_start(void *p);

static u8 hh_gatt_if(void) {
  u8 *hh = hh_cb_ptr_slot;
  return rd8(hh, 0x13ddU);
}

static int dev_is_current(void *p) {
  u16 id = rd16(p, OFF_CONN_ID);
  if (id == 0xffffU) return 0;
  return find_dev_conn(id) == p;
}

enum { R_TRACK, R_WAIT, R_READY, R_RETRY, R_FAILED, R_DONE };
enum { R_WAIT_MS = 4000, R_INIT_MS = 6000, R_POLL_MS = 40 };
enum { R_LOG_WAIT = 1, R_LOG_DISC, R_LOG_SEARCH, R_LOG_OPEN,
       R_LOG_TIMEOUT, R_LOG_NO_HID, R_LOG_INCOMPLETE, R_LOG_ALARM };

static void reconnect_log(u32 event) {
  u64 format[2];
  wr64(format, 0, 0x6320327233676f68ULL); /* "hog3r2 c" */
  wr64(format, 8, 0x000075252075253dULL); /* "=%u %u" */
  trace_log(0x501, (const char *)format, (u32)reconnect.conn, event);
}

#ifndef HOGP_TARGET_BYTES
#define HOGP_TARGET_BYTES 0x02,0x00,0x00,0x00,0x00,0x01
#endif
static int target_address(const void *a) {
  const u8 target[6] = { HOGP_TARGET_BYTES };
  for (u32 i = 0; i < 6; ++i) if (rd8(a, i) != target[i]) return 0;
  return 1;
}
static int is_target(const void *p) { return target_address((const u8 *)p + OFF_HAPP); }

__attribute__((noinline)) void reconnect_new(void *p, const void *data) {
  if (!p || !data || rd8(data, 0) || !is_target(p)) return;
  ++reconnect.epoch;
  reconnect.pcb = p;
  reconnect.conn = rd16(data, 2);
  reconnect.cache = 0;
  reconnect.srcb = 0;
  reconnect.phase = R_TRACK;
}

static int reconnect_link(void *p) {
  u16 id;
  return p && is_target(p) &&
         rd16(p, OFF_CONN_ID) == reconnect.conn && dev_is_current(p) &&
         gatt_live(hh_gatt_if(), (const u8 *)p + OFF_HAPP, &id, BTA_TRANSPORT_LE) &&
         id == reconnect.conn;
}
static int reconnect_live(void *p) {
  return p && rd8(p, OFF_STATE) == 2 && reconnect_link(p);
}

static int hid_ready(void *p) {
  if (!rd8(p, OFF_HIDSVC) || !rd16(p, 0x148) || !rd64(p, 0x138) ||
      rd64(p, 0x150) != rd64(p, 0x138)) return 0;
  for (u32 i = 0; i < RPT_MAX; ++i) {
    const u8 *r = (const u8 *)p + OFF_RPT + i * RPT_SIZE;
    if (rd8(r, 1) && rd8(r, 4) == 1 && rd16(r, 6) == 0x2a4d &&
        rd8(r, 3) && rd16(r, 10) == 1) return 1;
  }
  return 0;
}

static int has_primary_hid(const void *cache) {
  /* Use the exact vendor UUID constructor/equality used at 0x80170..0x8018c. */
  struct uuid128 hid = uuid16(0x1812);
  const void *end = list_end(cache), *node = list_begin(cache);
  for (u32 i = 0; i < 128 && node && node != end; ++i, node = list_next(node)) {
    const void *service = list_node(node);
    if (service && uuid_equal(service, &hid) && rd8(service, 16)) return 1;
  }
  return 0;
}

/* Match the libstdc++-independent libc++ bucket lookup in the pinned vendor
 * binary's gatt_execute_next_op (0x84420 / 0x84524). Null means absent;
 * sentinel 1 means malformed/overlong, conservatively not idle. */
static const void *queue_bucket_find(const void *table, u16 id) {
  u64 n = rd64(table, 8);
  if (!n) return 0;
  const void *buckets = (const void *)(uptr)rd64(table, 0);
  if (!buckets || n > 4096) return (const void *)1;
  u32 count = (u32)n, bucket = id % count;
  const void *node = (const void *)(uptr)rd64(buckets, bucket * 8);
  if (node) node = (const void *)(uptr)rd64(node, 0);
  for (u32 step = 0; node && step < 128; ++step) {
    u64 hash = rd64(node, 8);
    if (hash > 0xffff) return (const void *)1;
    if ((u32)hash % count != bucket) return 0;
    if (hash == id && rd16(node, 16) == id) return node;
    node = (const void *)(uptr)rd64(node, 0);
  }
  return node ? (const void *)1 : 0;
}

static int hogp_queue_idle(u16 id) {
  if (queue_bucket_find(hogp_executing_set, id) || att_inflight(id)) return 0;
  const void *pending = queue_bucket_find(hogp_pending_map, id);
  return !pending || (pending != (const void *)1 && !rd64(pending, 40));
}

static void reconnect_fail(void *p, u32 reason) {
  reconnect.phase = R_FAILED;
  reconnect_log(reason);
  wr8(p, OFF_STATUS, 7); /* BTA_HH_ERR_SDP */
  wr8(p, OFF_DISC, rd8(p, OFF_DISC) | 1); /* native open-failure releases HID cache */
  /* Close only this GATT client, not HOGP's API disconnect action (which
   * cancels its background open). Normal event 5 reports the open error. */
  void *clcb = find_clcb(reconnect.conn);
  if (clcb && rd8(clcb, 43) == 2) {
    /* CONNECTED's close action consumes the header inline. DISCOVERING's
     * different action is not allowed to take this stack-backed message. */
    u64 hdr;
    wr64(&hdr, 0, ((u64)reconnect.conn << 48) | 0x1f08);
    native_gatt_event(clcb, 0x1f08, &hdr);
  } else {
    native_close(reconnect.conn);
  }
}

static void reconnect_tick(void *epoch);

static void reconnect_arm(u64 delay) {
  reconnect.wake_at = boottime_ms() + delay;
  alarm_on_bta(reconnect.alarm, delay, reconnect_tick, (void *)(uptr)reconnect.epoch);
}

/* Run on the same task runner as BTA. This calls the real search action in a
 * separate task after disc_cmpl returns. Unlike an untagged queued 0x1f09,
 * this action cannot be delivered to a reused conn_id by our own retry. */
static void reconnect_tick(void *epoch) {
  if ((uptr)epoch != reconnect.epoch) return;
  u8 phase = reconnect.phase;
  if (phase != R_WAIT && phase != R_READY && phase != R_RETRY) return;
  void *p = reconnect.pcb;
  if (!reconnect_live(p)) return;
  u64 now = boottime_ms();
  if (now < reconnect.wake_at) {
    /* A previous posted alarm invocation may see the new alarm payload. */
    reconnect_arm(reconnect.wake_at - now);
    return;
  }
  if (now >= reconnect.expires_at) { reconnect_fail(p, R_LOG_TIMEOUT); return; }
  if (phase != R_READY) { reconnect_arm(reconnect.expires_at - now); return; }

  void *clcb = find_clcb(reconnect.conn);
  const void *srcb = clcb ? (const void *)(uptr)rd64(clcb, 24) : 0;
  const void *cache = srcb ? gattc_get_services(reconnect.conn) : 0;
  const void *rcb = clcb ? (const void *)(uptr)rd64(clcb, 16) : 0;
  if (!srcb || srcb != reconnect.srcb || rd8(clcb, 43) != 2 || rd8(clcb, 40) == 1 || rd8(clcb, 41) ||
      rd8(clcb, 44) || rd8(srcb, 8) || !cache || cache != reconnect.cache ||
      rd64(clcb, 32) || !rcb || rd64(rcb, 0) != (uptr)hh_gatt_cb ||
      !hogp_queue_idle(reconnect.conn)) {
    u64 remaining = reconnect.expires_at - now;
    reconnect_arm(remaining < R_POLL_MS ? remaining : R_POLL_MS);
    return;
  }
  if (!has_primary_hid(cache)) { reconnect_fail(p, R_LOG_NO_HID); return; }

  reconnect.phase = R_RETRY;
  reconnect.expires_at = now + R_INIT_MS;
  reconnect_arm(R_INIT_MS);
  reconnect_log(R_LOG_SEARCH);
  dereg_input_notif(p);
  /* Forget only HOGP setup for an open that has not been published. */
  wr64(p, 24, 0);
  wr16(p, 16, 0);
  osi_free_reset((u8 *)p + OFF_RPT_MAP);
  for (u32 i = 0; i < HID_SVC_SIZE; i += 8) wr64(p, OFF_HIDSVC + i, 0);
  wr8(p, OFF_CUR_SRVC, 0);
  wr8(p, OFF_CLT_CFG, 0);
  wr8(p, OFF_STATUS, 0);
  wr8(p, OFF_DISC, 1); /* HID discovery only; DIS already completed. */
  /* bta_gattc_search only reads the optional UUID at +8. NULL enumerates the
   * actual cache; the real SEARCH_CMPL and HOGP handler select HID 0x1812. */
  volatile u64 request[2] = {0, 0};
  native_search(clcb, (void *)request);
}

__attribute__((noinline)) int reconnect_gate(void *p) {
  if (p != reconnect.pcb || !p || !is_target(p) || rd8(p, OFF_STATE) != 2 ||
      rd16(p, OFF_CONN_ID) != reconnect.conn || rd8(p, OFF_DISC)) return 0;
  if (reconnect.phase == R_FAILED) return 1;
  if (!reconnect_live(p)) return 1;
  if (reconnect.phase == R_WAIT || reconnect.phase == R_READY) return 1;
  if (hid_ready(p)) {
    if (reconnect.phase == R_RETRY) reconnect_log(R_LOG_OPEN);
    reconnect.phase = R_DONE;
    return 0;
  }
  if (reconnect.phase == R_RETRY || reconnect.phase == R_DONE) {
    reconnect_fail(p, R_LOG_INCOMPLETE);
    return 1;
  }
  if (reconnect.phase != R_TRACK) return 1;
  if (!reconnect.alarm) {
    u64 name;
    wr64(&name, 0, 0x31722d70676f68ULL); /* "hogp-r1" */
    reconnect.alarm = alarm_new((const char *)&name);
  }
  if (!reconnect.alarm) { reconnect_fail(p, R_LOG_ALARM); return 1; }
  reconnect_log(R_LOG_WAIT);
  reconnect.expires_at = boottime_ms() + R_WAIT_MS;
  reconnect.phase = reconnect.cache ? R_READY : R_WAIT;
  reconnect_arm(reconnect.cache ? 1 : R_WAIT_MS);
  return 1;
}

/* Actual ATT discovery start, not a queued rediscovery or cache load. */
__attribute__((noinline)) void reconnect_discovery_start(const void *srcb) {
  if (!srcb || !target_address((const u8 *)srcb + 1)) return;
  ++reconnect.generation;
  reconnect.cache = 0;
  reconnect.srcb = 0;
  if (reconnect.phase == R_READY) reconnect.phase = R_WAIT;
}

/* The caller is the successful wire-discovery path after it has broadcast
 * the completion to every CLCB sharing this server (possibly recursively). */
__attribute__((noinline)) void reconnect_discovery(const void *srcb, u64 epoch,
                                                  u64 generation) {
  if (!srcb || !target_address((const u8 *)srcb + 1) ||
      epoch != reconnect.epoch || generation != reconnect.generation ||
      (reconnect.phase != R_TRACK && reconnect.phase != R_WAIT && reconnect.phase != R_READY) ||
      !reconnect_link(reconnect.pcb) ||
      (rd8(reconnect.pcb, OFF_STATE) != 2 && rd8(reconnect.pcb, OFF_STATE) != 4)) return;
  void *clcb = find_clcb(reconnect.conn);
  if (!clcb || (const void *)(uptr)rd64(clcb, 24) != srcb) return;
  const void *cache = !rd8(srcb, 8) ? gattc_get_services(reconnect.conn) : 0;
  reconnect.cache = cache;
  reconnect.srcb = cache ? srcb : 0;
  if (cache) reconnect_log(R_LOG_DISC);
  if (reconnect.phase != R_TRACK) {
    u64 now = boottime_ms();
    reconnect.phase = cache ? R_READY : R_WAIT;
    reconnect_arm(cache || now >= reconnect.expires_at ? 1 : reconnect.expires_at - now);
  }
}

/* Only re-register reports that HTC's original register_ba=true path would
 * enable for the current protocol mode. All target registrations are
 * transactional: on the first failure, valid entries are deregistered. */
__attribute__((noinline)) void finish_recovery(void *p) {
  if (!p) return;
  volatile u8 *e = dev_entry(p, 0);
  if (!e || rd8((const void *)e, 10) == 0) return;

  if (rd8(p, OFF_STATE) != HH_CONN_ST || rd8(p, OFF_DISC) != 0 ||
      rd16(p, OFF_CONN_ID) != rd16((const void *)e, 8)) {
    wr8((void *)e, 10, 0);
    wr8((void *)e, 11, 0);
    wr8(p, OFF_CUR_SRVC, 0);
    wr8(p, OFF_CLT_CFG, 0);
    return;
  }

  if (rd8((const void *)e, 11) != 0) {
    wr8((void *)e, 10, 0);
    wr8((void *)e, 11, 0);
    wr8(p, OFF_CUR_SRVC, 0);
    wr8(p, OFF_CLT_CFG, 0);
    recovery_start(p);
    return;
  }

  int inputs = 0;
  int cccd_ok = 1;
  for (int i = 0; i < RPT_MAX; i++) {
    u8 *r = (u8 *)p + OFF_RPT + (u32)i * RPT_SIZE;
    if (rd8(r, 1) == 1 && rd8(r, 4) == 1) {
      inputs++;
      if (rd16(r, 10) != 1) cccd_ok = 0;
    }
  }
  if (!cccd_ok || inputs == 0) {
    wr8((void *)e, 10, 0);
    wr8((void *)e, 11, 0);
    wr8(p, OFF_CUR_SRVC, 0);
    wr8(p, OFF_CLT_CFG, 0);
    return;
  }

  u8 gif = hh_gatt_if();
  u16 handles[RPT_MAX];
  int reg_count = 0;
  int hid_regs = 0;
  int failed = 0;
  u8 mode = rd8(p, OFF_MODE);
  const void *bda = (const u8 *)p + OFF_HAPP;

  for (int i = 0; i < RPT_MAX; i++) {
    u8 *r = (u8 *)p + OFF_RPT + (u32)i * RPT_SIZE;
    if (rd8(r, 1) != 1 || rd8(r, 4) != 1 || rd16(r, 10) != 1) continue;
    u16 uuid = rd16(r, 6);
    u16 handle = (u16)rd8(r, 3);
    int action = 0;
    if (uuid == 0x2a19U) {
      action = 1;
    } else if (mode == HH_BOOT_MODE) {
      if (uuid == 0x2a22U || uuid == 0x2a33U) action = 1;
      else if (uuid == 0x2a4dU) action = -1;
    } else if (mode == HH_REPORT_MODE) {
      if (uuid == 0x2a4dU) action = 1;
      else if (uuid == 0x2a22U || uuid == 0x2a33U) action = -1;
    }
    if (action == 1) {
      if (gatt_reg_notif(gif, bda, handle) != 0) {
        failed = 1;
        break;
      }
      if (reg_count < RPT_MAX) handles[reg_count++] = handle;
      if (uuid != 0x2a19U) hid_regs++;
    } else if (action == -1) {
      (void)gatt_dereg_notif(gif, bda, handle);
    }
  }

  if (failed || reg_count == 0 || hid_regs == 0) {
    /* Battery alone is not recovery of the HID input path. Roll back every
     * registration made by this attempt. */
    for (int j = 0; j < reg_count; j++)
      (void)gatt_dereg_notif(gif, bda, handles[j]);
    wr8((void *)e, 10, 0);
    wr8((void *)e, 11, 0);
    wr8(p, OFF_CUR_SRVC, 0);
    wr8(p, OFF_CLT_CFG, 0);
    return;
  }

  wr8((void *)e, 10, 0);
  wr8((void *)e, 11, 0);
  wr8(p, OFF_CUR_SRVC, 0);
  wr8(p, OFF_CLT_CFG, 0);
}

__attribute__((noinline)) int recovery_start(void *p) {
  if (!p || rd8(p, OFF_STATE) != HH_CONN_ST || rd8(p, OFF_DISC) != 0) return 0;
  if (!dev_is_current(p)) return 0;
  /* HTC's srvc_search_cmpl immediately calls list_begin() on the result of
   * BTA_GATTC_GetServices() without a NULL check. During the SC/disconnect
   * race the GATT link can already be gone while HOGP still reports CONN;
   * abort before touching the HOGP cache in that case. The pending marker is
   * retained and the normal close path clears it. */
  if (!gattc_get_services(rd16(p, OFF_CONN_ID))) return 0;
  volatile u8 *e = dev_entry(p, 1);
  if (!e) return 0;
  if (rd8((const void *)e, 10) != 0) {
    wr8((void *)e, 11, 1);
    return 1;
  }

  wr16((void *)e, 8, rd16(p, OFF_CONN_ID));
  wr8((void *)e, 10, 1);
  wr8((void *)e, 11, 0);

  /* Remove subscriptions from the old HTC report table before discarding it.
   * GATT normally cleared these on Service Changed; repeated/partial SC ranges
   * can leave some entries, so removal is deliberate and idempotent. */
  dereg_input_notif(p);
  u8 gif = hh_gatt_if();
  for (int i = 0; i < RPT_MAX; i++) {
    u8 *r = (u8 *)p + OFF_RPT + (u32)i * RPT_SIZE;
    if (rd8(r, 1) == 1 && rd8(r, 4) == 1 && rd16(r, 6) == 0x2a19U)
      (void)gatt_dereg_notif(gif, (const u8 *)p + OFF_HAPP, (u16)rd8(r, 3));
  }

  /* Free and zero only the HOGP report/service cache (HTC one-service layout,
   * size 0x118 at +0x40). No UHID or transport state is destroyed. */
  osi_free_reset((void *)((u8 *)p + OFF_RPT_MAP));
  volatile u64 *q = (volatile u64 *)((u8 *)p + OFF_HIDSVC);
  for (int i = 0; i < (int)(HID_SVC_SIZE / sizeof(u64)); i++) q[i] = 0;

  wr8(p, 0x2dU, 0);
  wr8(p, OFF_CUR_SRVC, 0);
  wr8(p, OFF_CLT_CFG, 0);
  wr8(p, OFF_STATUS, 0);

  volatile u64 search_cmpl[2];
  search_cmpl[0] = (u64)rd16(p, OFF_CONN_ID);
  search_cmpl[1] = 0;
  srvc_search_cmpl((void *)search_cmpl);
  return 1;
}

__attribute__((noinline)) void gatt_discovery_done(void *clcb) {
  if (!clcb) return;
  if (rd8(clcb, 8) != BTA_TRANSPORT_LE) return;
  if (rd8(clcb, 40) == 1) return; /* an immediate rediscovery is scheduled */
  void *srcb = (void *)rd64(clcb, 24);
  if (!srcb || rd8(srcb, 8) != 0) return;

  void *pcb = find_dev_bda((const u8 *)srcb + 1);
  if (!pcb) {
    srv_clear(srcb);
    return;
  }
  if (rd8(pcb, OFF_STATE) != HH_CONN_ST) return;
  if (rd8(pcb, OFF_DISC) != 0) return;
  if (!srv_find(srcb, 0)) return;
  if (recovery_start(pcb)) (void)srv_find(srcb, 1);
}

__attribute__((noinline)) void open_completed(void *pcb) {
  if (!pcb || rd8(pcb, OFF_STATE) != HH_CONN_ST || rd8(pcb, OFF_DISC) != 0)
    return;
  void *srcb = gattc_find_srcb((const u8 *)pcb + OFF_HAPP);
  if (!srcb || rd8(srcb, 8) != 0) return;
  /* A Service Changed indication received while this first connection was
   * still discovering was already followed by HTC's GATT rediscovery and by
   * the HOGP service/report discovery that just populated this connection's
   * report map. Consume that pending marker, but do NOT start another HOGP
   * rebuild here: bta_hh_le_open_cmpl returns before BTIF consumes the UHID
   * open event and sends BTA_HH_GET_DSCP_EVT. Rebuilding now would clear the
   * HID service/report cache (including the freshly read 283-byte report map)
   * before that descriptor request, producing dscp_len=0 and UHID -EINVAL.
   * Post-connection Service Changed recovery remains driven only by
   * gatt_discovery_done when the device is already in HH_CONN_ST. */
  (void)srv_find(srcb, 1);
}

/* bta_hh_le_gatt_disc_cmpl skips the write-complete path when discovery did
 * not finish successfully. Clear only our recovery state in that case so a
 * later Service Changed is not blocked by a stale in-progress record. */
__attribute__((noinline)) void recovery_disc_failed(void *p, u8 status) {
  if (!p || status == 0 || status == 8) return;
  volatile u8 *e = dev_entry(p, 0);
  if (!e || rd8((const void *)e, 10) == 0) return;
  wr8((void *)e, 10, 0);
  wr8((void *)e, 11, 0);
  wr8(p, OFF_CUR_SRVC, 0);
  wr8(p, OFF_CLT_CFG, 0);
}
