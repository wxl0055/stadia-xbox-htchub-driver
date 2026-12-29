.text


/* The first instruction of bta_gattc_disc_cmpl is relocated and the original
 * body is called as a continuation. Recovery work runs only after it returns. */
.global gatt_disc_wrapper
gatt_disc_wrapper:
    sub sp, sp, #16
    stp x30, x0, [sp]
    sub sp, sp, #0x40
    adr x30, gatt_after_original
    b GATT_DISC_AFTER_FIRST_SYM
gatt_after_original:
    ldr x0, [sp, #8]
    bl gatt_discovery_done
    ldr x30, [sp, #0]
    add sp, sp, #16
    ret

.global reconnect_wire_start
reconnect_wire_start:
    /* Replaces BL at 0x63aa8, preserving the vendor init's arguments and result. */
    stp x0, x30, [sp, #-16]!
    bl reconnect_discovery_start
    ldp x0, x30, [sp], #16
    b R_INIT_CACHE

.global reconnect_wire_done
reconnect_wire_done:
    /* Replaces BL at 0x67a80 where the genuine on-air enumeration succeeded. */
    sub sp, sp, #32
    stp x0, x30, [sp]
    adrp x9, reconnect_state_slot
    add x9, x9, :lo12:reconnect_state_slot
    ldr x10, [x9, #16]
    ldr x11, [x9, #56]
    stp x10, x11, [sp, #16]
    bl R_RESET_DISC
    ldr x0, [sp]
    ldp x1, x2, [sp, #16]
    bl reconnect_discovery
    ldr x30, [sp, #8]
    add sp, sp, #32
    ret

/* First-connect Service Changed isolation: after the initial HOGP open
 * completes, consume a pending marker that arrived while opening was in
 * progress. Do not rebuild here; BTIF has not yet received the descriptor
 * request and the original discovery already refreshed this connection. */
.global open_cmpl_wrapper
open_cmpl_wrapper:
    sub sp, sp, #16
    str x30, [sp, #0]
    str x0, [sp, #8]
    bl reconnect_gate
    cbnz w0, 1f
    ldr x0, [sp, #8]
    sub sp, sp, #0x80
    adr x30, open_after_original
    b OPEN_CMPL_AFTER_FIRST_SYM
1:
    ldr x30, [sp]
    add sp, sp, #16
    ret
open_after_original:
    ldr x0, [sp, #8]
    bl open_completed
    ldr x30, [sp, #0]
    add sp, sp, #16
    ret

/* HTC's HOGP discovery completion tail-calls the report CCCD writer on its
 * success path and returns directly on a discovery failure. Wrap both exits:
 * recovery_disc_failed() clears an in-progress record only for the failure
 * statuses that bypass the CCCD completion hook. */
.global hogp_disc_wrapper
hogp_disc_wrapper:
    sub sp, sp, #32
    str x30, [sp, #0]
    str x0, [sp, #8]
    str w1, [sp, #16]
    stp x20, x19, [sp, #-32]!
    adr x30, hogp_after_original
    b HOGP_DISC_AFTER_FIRST_SYM
hogp_after_original:
    ldr x0, [sp, #8]
    ldr w1, [sp, #16]
    bl recovery_disc_failed
    ldr x30, [sp, #0]
    add sp, sp, #32
    ret

.global reconnect_open_entry
reconnect_open_entry:
    sub sp, sp, #32
    stp x0, x1, [sp]
    str x30, [sp, #16]
    bl reconnect_new
    ldr x30, [sp, #16]
    ldp x0, x1, [sp], #32
    sub sp, sp, #0x30
    b R_OPEN_RESUME

.global reconnect_close_evt
reconnect_close_evt:
    /* Original x20 is the peer PCB; x0 is the allocated close message. */
    adrp x10, reconnect_state_slot
    add x10, x10, :lo12:reconnect_state_slot
    ldr x11, [x10]
    cmp x11, x20
    b.ne 1f
    str xzr, [x10]
    ldr x11, [x10, #16]
    add x11, x11, #1
    str x11, [x10, #16]
1:
    strh w9, [x20, #344]
    b R_CLOSE_EVT_RESUME

/* Preserve original first instruction of bta_hh_gatt_close while clearing
 * per-device recovery flags. The existing callback guards independently reject
 * stale connection IDs. */
.global clear_on_open_conn
clear_on_open_conn:
    adrp x9, rec_dev_table
    add x9, x9, :lo12:rec_dev_table
    mov w10, #32
coch_loop:
    ldr x11, [x9]
    cbz x11, coch_miss
    cmp x11, x0
    b.eq coch_hit
    add x9, x9, #16
    subs w10, w10, #1
    b.ne coch_loop
    b coch_miss
coch_hit:
    str xzr, [x9, #8]
coch_miss:
    ldrb w8, [x0, #42]
    b OPEN_CONN_RESUME_SYM

.global clear_on_close
clear_on_close:
    adrp x9, rec_dev_table
    add x9, x9, :lo12:rec_dev_table
    mov w10, #32
clch_loop:
    ldr x11, [x9]
    cbz x11, clch_miss
    cmp x11, x0
    b.eq clch_hit
    add x9, x9, #16
    subs w10, w10, #1
    b.ne clch_loop
    b clch_miss
clch_hit:
    str xzr, [x9, #8]
clch_miss:
    /* Also release a still-pending GATT server rebuild for this device. The
     * server slot can be reused on reconnect; the recorded BDA prevents
     * touching another connection's pending rebuild. */
    adrp x9, rec_srv_table
    add x9, x9, :lo12:rec_srv_table
    mov w10, #32
clch_srv_loop:
    ldr x11, [x9]
    cbz x11, clch_srv_miss
    ldur w12, [x9, #10]
    ldur w13, [x0, #0x20]
    cmp w12, w13
    b.ne clch_srv_next
    ldurh w12, [x9, #14]
    ldurh w13, [x0, #0x24]
    cmp w12, w13
    b.ne clch_srv_next
    strb wzr, [x9, #8]
clch_srv_next:
    add x9, x9, #16
    subs w10, w10, #1
    b.ne clch_srv_loop
clch_srv_miss:
    sub sp, sp, #0x50
    b CLOSE_RESUME_SYM

/* bta_hh_le_write_rpt_clt_cfg has finished all CCCD writes when it reaches
 * 0x7f1b0. Run validation/registration and retain the original w0=0 result. */
.global write_done_hook
write_done_hook:
    sub sp, sp, #16
    str x30, [sp, #0]
    mov x0, x19
    bl finish_recovery
    ldr x30, [sp, #0]
    add sp, sp, #16
    mov w0, wzr
    b WRITE_DONE_RESUME_SYM

/* Mark only a validated Service Changed indication. This replaces the
 * `strb w8,[x19,#45]` at 0x64d80 and preserves all live argument registers. */
.global mark_srv_pending
mark_srv_pending:
    adrp x9, rec_srv_table
    add x9, x9, :lo12:rec_srv_table
    mov w10, #32
msp_loop:
    ldr x11, [x9]
    cbz x11, msp_alloc
    cmp x11, x19
    b.eq msp_hit
    add x9, x9, #16
    subs w10, w10, #1
    b.ne msp_loop
    b msp_miss
msp_alloc:
    str x19, [x9]
msp_hit:
    mov w11, #1
    strb w11, [x9, #8]
    ldrb w11, [x19, #1]
    strb w11, [x9, #10]
    ldrb w11, [x19, #2]
    strb w11, [x9, #11]
    ldrb w11, [x19, #3]
    strb w11, [x9, #12]
    ldrb w11, [x19, #4]
    strb w11, [x9, #13]
    ldrb w11, [x19, #5]
    strb w11, [x9, #14]
    ldrb w11, [x19, #6]
    strb w11, [x9, #15]
msp_miss:
    strb w8, [x19, #45]
    b SRVC_MARK_AFTER_SYM

/* Reject asynchronous HTC callbacks whose conn_id no longer maps to the
 * callback's tBTA_HH_DEV_CB. Exact original first instructions are replayed
 * after restoring all argument registers. */
.macro GUARD name, resume, dataoff, firstword
.global \name
\name:
    sub sp, sp, #96
    str x30, [sp, #0]
    stp x0, x1, [sp, #16]
    stp x2, x3, [sp, #32]
    stp x4, x5, [sp, #48]
    stp x6, x7, [sp, #64]
    bl FIND_DEV_CONN_SYM
    ldr x9, [sp, #\dataoff]
    cmp x0, x9
    b.ne 1f
    ldr x30, [sp, #0]
    ldp x0, x1, [sp, #16]
    ldp x2, x3, [sp, #32]
    ldp x4, x5, [sp, #48]
    ldp x6, x7, [sp, #64]
    add sp, sp, #96
    .inst \firstword
    b \resume
1:
    ldr x30, [sp, #0]
    add sp, sp, #96
    ret
.endm

GUARD guard_write_rpt_ctl_cfg_cb, RESUME_WRITE_RPT_CTL, 40, 0xf81d0ff5
GUARD guard_write_proto_mode_cb,  RESUME_WRITE_PROTO, 40, 0xd10103ff
GUARD guard_get_protocol_mode_cb, RESUME_GET_PROTO, 56, 0xd10103ff
GUARD guard_read_report_cb,       RESUME_READ_REPORT, 56, 0xd101c3ff
GUARD guard_write_report_cb,      RESUME_WRITE_REPORT, 40, 0xd10143ff
GUARD guard_write_scpp_cb,        RESUME_WRITE_SCPP, 40, 0xd101c3ff
GUARD guard_read_hid_info_cb,     RESUME_READ_HID_INFO, 56, 0xf81c0ff7
GUARD guard_read_hid_report_map_cb, RESUME_READ_HID_MAP, 56, 0xf81b0ff9
GUARD guard_read_ext_rpt_ref_desc_cb, RESUME_READ_EXT_REF, 56, 0xf81c0ff7
GUARD guard_read_report_ref_desc_cb, RESUME_READ_RPT_REF, 56, 0xf81b0ff9

/* This callback has two verified data forms in HTC: p_cb (the battery read
 * path) and one of the 20 report entries (the descriptor read path). Reject
 * callbacks from another device and pointers outside the current report table,
 * while preserving both legitimate forms and the original x4 read. */
.global guard_read_report_descriptor_ccc_cb
guard_read_report_descriptor_ccc_cb:
    sub sp, sp, #96
    str x30, [sp, #0]
    stp x0, x1, [sp, #16]
    stp x2, x3, [sp, #32]
    stp x4, x5, [sp, #48]
    stp x6, x7, [sp, #64]
    bl FIND_DEV_CONN_SYM
    ldr x9, [sp, #56]
    cbz x9, grd_reject
    cmp x9, x0
    b.eq grd_accept
    add x10, x0, #0x42
    mov w11, #20
grd_loop:
    cmp x9, x10
    b.eq grd_accept
    add x10, x10, #12
    subs w11, w11, #1
    b.ne grd_loop
    b grd_reject
grd_accept:
    ldr x30, [sp, #0]
    ldp x0, x1, [sp, #16]
    ldp x2, x3, [sp, #32]
    ldp x4, x5, [sp, #48]
    ldp x6, x7, [sp, #64]
    add sp, sp, #96
    .inst 0x79400088
    b RESUME_READ_REPORT_DESC_CCC
grd_reject:
    ldr x30, [sp, #0]
    add sp, sp, #96
    ret

.section .note.GNU-stack,"",%progbits
