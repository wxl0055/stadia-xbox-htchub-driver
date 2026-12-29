OUTPUT_FORMAT("elf64-littleaarch64")
ENTRY(gatt_disc_wrapper)
SECTIONS {
  . = 0x3af700;
  .text : { *(.text .text.*) }
  .rodata : { *(.rodata .rodata.*) }
  .data : { *(.data .data.*) }
  .bss : { *(.bss .bss.*) }
  /DISCARD/ : { *(.comment) *(.note.GNU-stack) *(.note.gnu.property) *(.eh_frame*) *(.ARM.exidx*) }
}
rec_dev_table = 0x5bd000;
rec_srv_table = 0x5bd200;
reconnect_state_slot = 0x5bd400;
R_FIND_CLCB = 0x6a2a0;
R_GATT_LIVE = 0x1dbb18;
R_ALARM_NEW = 0x24e7bc;
R_ALARM_SET = 0x24f11c;
R_BOOTTIME = 0x25ce70;
R_NATIVE_SEARCH = 0x6482c;
R_NATIVE_CLOSE = 0x65f84;
R_GATT_EVENT = 0x69510;
R_PENDING_MAP = 0x3e07d0;
R_EXECUTING_SET = 0x3e07f8;
R_ATT_ACTIVE = 0x1f3bb8;
R_UUID16 = 0x2e77c0;
R_UUID_EQ = 0x2e788c;
R_TRACE = 0x33f6c;
R_INIT_CACHE = 0x67258;
R_RESET_DISC = 0x6362c;
R_HH_GATT_CB = 0x7d3dc;
R_LIST_BEGIN = 0x254404;
R_LIST_END = 0x25447c;
R_LIST_NODE = 0x2544e8;
R_LIST_NEXT = 0x254560;
R_OPEN_RESUME = 0x7fd98;
R_CLOSE_EVT_RESUME = 0x7d494;
hh_cb_ptr_slot = 0x3ceae8;
_Z32bta_hh_le_find_dev_cb_by_conn_idt = 0x7d5a4;
_Z28bta_hh_le_find_dev_cb_by_bdaRK10RawAddress = 0x7d74c;
_Z26bta_hh_le_srvc_search_cmplP22tBTA_GATTC_SEARCH_CMPL = 0x8007c;
_Z32bta_hh_le_deregister_input_notifP14tBTA_HH_DEV_CB = 0x7eae0;
_Z18osi_free_and_resetPPv = 0x251748;
_Z34BTA_GATTC_RegisterForNotificationshRK10RawAddresst = 0x66480;
_Z36BTA_GATTC_DeregisterForNotificationshRK10RawAddresst = 0x66aac;
_Z19bta_gattc_find_srcbRK10RawAddress = 0x6a8bc;
_Z21BTA_GATTC_GetServicest = 0x66128;
FIND_DEV_CONN_SYM = 0x7d5a4;
GATT_DISC_AFTER_FIRST_SYM = 0x63fe0;
OPEN_CONN_RESUME_SYM = 0x7d550;
CLOSE_RESUME_SYM = 0x80d9c;
OPEN_CMPL_AFTER_FIRST_SYM = 0x7ebf4;
HOGP_DISC_AFTER_FIRST_SYM = 0x7ffb8;
WRITE_DONE_RESUME_SYM = 0x7f1b4;
SRVC_MARK_AFTER_SYM = 0x64d84;
RESUME_WRITE_RPT_CTL = 0x7f250;
RESUME_WRITE_PROTO = 0x7f548;
RESUME_GET_PROTO = 0x7f7ac;
RESUME_READ_REPORT = 0x8233c;
RESUME_WRITE_REPORT = 0x83a84;
RESUME_WRITE_SCPP = 0x83fe0;
RESUME_READ_HID_INFO = 0x858c0;
RESUME_READ_HID_MAP = 0x859a8;
RESUME_READ_EXT_REF = 0x85b90;
RESUME_READ_RPT_REF = 0x85c9c;
RESUME_READ_REPORT_DESC_CCC = 0x809e4;
