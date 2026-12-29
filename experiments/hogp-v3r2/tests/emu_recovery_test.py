#!/usr/bin/env python3
"""Execute the injected AArch64 recovery code with controlled HTC callbacks.

This is an offline state-machine test.  The real patched ELF segments are mapped
by their PT_LOAD headers, and all injected C/assembly instructions are executed
by Unicorn.  HTC functions outside the injected layer are replaced by stubs that
record calls, mutate the fake tBTA_HH_DEV_CB, and return.  It is not an HTC
runtime/device test.
"""

import struct
import sys
import uuid
from pathlib import Path

from elftools.elf.elffile import ELFFile
from unicorn import (
    Uc,
    UC_ARCH_ARM64,
    UC_HOOK_CODE,
    UC_HOOK_MEM_INVALID,
    UC_MODE_ARM,
    UC_PROT_ALL,
    UC_PROT_READ,
    UC_PROT_WRITE,
)
from unicorn.arm64_const import (
    UC_ARM64_REG_LR,
    UC_ARM64_REG_PC,
    UC_ARM64_REG_SP,
    UC_ARM64_REG_W8,
    UC_ARM64_REG_X0,
    UC_ARM64_REG_X1,
    UC_ARM64_REG_X2,
    UC_ARM64_REG_X3,
    UC_ARM64_REG_X4,
    UC_ARM64_REG_X5,
    UC_ARM64_REG_X6,
    UC_ARM64_REG_X7,
    UC_ARM64_REG_X8,
    UC_ARM64_REG_X9,
    UC_ARM64_REG_X10,
    UC_ARM64_REG_X11,
    UC_ARM64_REG_X19,
    UC_ARM64_REG_X20,
    UC_ARM64_REG_X21,
    UC_ARM64_REG_X23,
    UC_ARM64_REG_X25,
)

BASE = Path(__file__).resolve().parents[1]
PATCHED_SO = BASE / "work/libbluetooth_qti.localpatch.so"
RECOVERY_ELF = BASE / "patch-src/recovery.elf"

P = 0x02002000
SRCB = 0x02003000
CLCB = 0x02004000
HH = 0x02005000
HEAP = 0x02006000
SENTINEL = 0x02000F00
RAM_BASE = 0x02000000
RAM_SIZE = 0x00040000
STACK_BASE = 0x07000000
STACK_SIZE = 0x00040000
STACK_TOP = STACK_BASE + STACK_SIZE - 0x100

DEV_TABLE = 0x005BD000
SRV_TABLE = 0x005BD200
HH_SLOT = 0x003CEAE8

OFF_ADDR = 0x20
OFF_APP_ID = 0x2D
OFF_MODE = 0x34
OFF_STATE = 0x35
OFF_DISC = 0x36
OFF_STATUS = 0x37
OFF_HIDSVC = 0x40
OFF_RPT = 0x42
OFF_RPT_MAP = 0x138
OFF_CONN_ID = 0x158
OFF_CUR_SRVC = 0x15B
OFF_CLT_CFG = 0x15C

HELPER_ADDR = {
    "find_dev_conn": 0x7D5A4,
    "find_dev_bda": 0x7D74C,
    "srvc_search_cmpl": 0x8007C,
    "dereg_input_notif": 0x7EAE0,
    "osi_free_reset": 0x251748,
    "gatt_reg_notif": 0x66480,
    "gatt_dereg_notif": 0x66AAC,
    "gattc_find_srcb": 0x6A8BC,
    "gattc_get_services": 0x66128,
}

ORIGINAL_RETURN = {
    0x63FE0: 0x40,
    0x7EBF4: 0x80,
    0x7FFB8: 0x20,
}

GATT_RESUME = {
    "guard_write_rpt_ctl_cfg_cb": (0x7F250, 48, 3),
    "guard_write_proto_mode_cb": (0x7F548, 0x40, 3),
    "guard_get_protocol_mode_cb": (0x7F7AC, 0x40, 5),
    "guard_read_report_cb": (0x8233C, 0x70, 5),
    "guard_write_report_cb": (0x83A84, 0x50, 3),
    "guard_write_scpp_cb": (0x83FE0, 0x70, 3),
    "guard_read_hid_info_cb": (0x858C0, 0x40, 5),
    "guard_read_hid_report_map_cb": (0x859A8, 0x50, 5),
    "guard_read_ext_rpt_ref_desc_cb": (0x85B90, 0x40, 5),
    "guard_read_report_ref_desc_cb": (0x85C9C, 0x50, 5),
}

REPORTS_DEFAULT = [
    (0x2A19, 0x30, 1),  # Battery input
    (0x2A4D, 0x31, 1),  # HID Report input
]

REPORTS_MODE_MIX = [
    (0x2A19, 0x30, 1),
    (0x2A4D, 0x31, 1),
    (0x2A22, 0x32, 1),
    (0x2A33, 0x33, 1),
]


def u16(data):
    return struct.unpack("<H", data)[0]


def load_segments(path):
    with open(path, "rb") as f:
        elf = ELFFile(f)
        out = []
        for seg in elf.iter_segments():
            if seg["p_type"] != "PT_LOAD":
                continue
            out.append(
                (
                    int(seg["p_vaddr"]),
                    int(seg["p_memsz"]),
                    int(seg["p_flags"]),
                    bytes(seg.data()),
                )
            )
        return out


def load_symbols(path):
    with open(path, "rb") as f:
        elf = ELFFile(f)
        symtab = elf.get_section_by_name(".symtab")
        return {
            sym.name: int(sym["st_value"])
            for sym in symtab.iter_symbols()
            if sym.name
        }


SEGMENTS = load_segments(PATCHED_SO)
SYMBOLS = load_symbols(RECOVERY_ELF)


def align_down(v):
    return v & ~0xFFF


def align_up(v):
    return (v + 0xFFF) & ~0xFFF


class Emu:
    def __init__(self):
        self.mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        for va, memsz, flags, data in SEGMENTS:
            start = align_down(va)
            end = align_up(va + memsz)
            prot = UC_PROT_ALL if flags & 1 else (UC_PROT_READ | UC_PROT_WRITE)
            self.mu.mem_map(start, end - start, prot)
            self.mu.mem_write(va, data)

        self.mu.mem_map(RAM_BASE, RAM_SIZE, UC_PROT_ALL)
        self.mu.mem_map(STACK_BASE, STACK_SIZE, UC_PROT_READ | UC_PROT_WRITE)
        self.mu.hook_add(UC_HOOK_CODE, self._on_code)
        self.mu.hook_add(UC_HOOK_MEM_INVALID, self._on_invalid)

        self.returned = False
        self.pc_hits = {}
        self.resume_capture = {}
        self.last_open_conn_w8 = None
        self.last_write_done_w0 = None
        self.open_cmpl_transition = False
        self.open_cmpl_resume_hits = 0
        self.gatt_disc_resume_hits = 0
        self.hogp_disc_resume_hits = 0
        self.clear_close_resume_hits = 0

        self.conn_id_valid = True
        self.bda_lookup = True
        self.gattc_lookup = True
        self.services_available = True
        self.srvc_populate = True
        self.registered = set()
        self.reg_attempts = []
        self.dereg_attempts = []
        self.srvc_calls = 0
        self.srvc_inputs = []
        self.osi_reset_calls = []
        self.input_dereg_calls = 0
        self.fail_handles = set()
        self.reports_spec = list(REPORTS_DEFAULT)
        self.bda = bytes([0x01, 0x02, 0x03, 0x04, 0x05, 0x06])

        self._init_fake_objects()
        self._init_code_intercepts()

    # ----- guest memory helpers -----
    def rd8(self, a):
        return self.mu.mem_read(a, 1)[0]

    def rd16(self, a):
        return u16(self.mu.mem_read(a, 2))

    def rd64(self, a):
        return struct.unpack("<Q", self.mu.mem_read(a, 8))[0]

    def wr8(self, a, v):
        self.mu.mem_write(a, bytes([v & 0xFF]))

    def wr16(self, a, v):
        self.mu.mem_write(a, struct.pack("<H", v & 0xFFFF))

    def wr64(self, a, v):
        self.mu.mem_write(a, struct.pack("<Q", v & 0xFFFFFFFFFFFFFFFF))

    def _init_fake_objects(self):
        self.wr64(HH_SLOT, HH)
        self.wr8(HH + 0x13DD, 5)
        self.wr8(P + OFF_STATE, 3)
        self.wr8(P + OFF_DISC, 0)
        self.wr16(P + OFF_CONN_ID, 0x1234)
        self.wr8(P + OFF_MODE, 0)
        self.wr16(P + OFF_RPT_MAP, 0)
        self.mu.mem_write(P + OFF_ADDR, self.bda)
        self.mu.mem_write(SRCB + 1, self.bda)
        self.wr8(SRCB + 8, 0)
        self.wr8(CLCB + 8, 2)
        self.wr64(CLCB + 24, SRCB)
        self.wr8(CLCB + 40, 0)
        self.set_reports(self.reports_spec, cfg=0)
        self.wr64(P + OFF_RPT_MAP, HEAP)

    def _init_code_intercepts(self):
        self.actions = {
            0x63FE0: self._return_gatt_disc,
            0x7EBF4: self._return_open_cmpl,
            0x7FFB8: self._return_hogp_disc,
            0x7D550: self._return_open_conn,
            0x80D9C: self._return_close,
            0x64D84: self._return_mark,
            0x7F1B4: self._return_write_done,
        }
        for name, (resume, adjust, data_index) in GATT_RESUME.items():
            self.actions[resume] = (
                lambda r=resume, a=adjust, d=data_index, n=name: self._return_guard(
                    n, r, a, d
                )
            )
        self.actions[0x809E4] = lambda: self._return_guard(
            "guard_read_report_descriptor_ccc_cb", 0x809E4, 0, 5
        )

        self.helpers = {
            HELPER_ADDR["find_dev_conn"]: self._stub_find_dev_conn,
            HELPER_ADDR["find_dev_bda"]: self._stub_find_dev_bda,
            HELPER_ADDR["srvc_search_cmpl"]: self._stub_srvc_search,
            HELPER_ADDR["dereg_input_notif"]: self._stub_dereg_input,
            HELPER_ADDR["osi_free_reset"]: self._stub_osi_free_reset,
            HELPER_ADDR["gatt_reg_notif"]: self._stub_gatt_reg,
            HELPER_ADDR["gatt_dereg_notif"]: self._stub_gatt_dereg,
            HELPER_ADDR["gattc_find_srcb"]: self._stub_gattc_find_srcb,
            HELPER_ADDR["gattc_get_services"]: self._stub_gattc_get_services,
        }

    # ----- test setup helpers -----
    def set_reports(self, spec, cfg=0):
        self.reports_spec = list(spec)
        for i in range(0x118 // 8):
            self.wr64(P + OFF_HIDSVC + i * 8, 0)
        self.wr8(P + OFF_HIDSVC, 1)
        for i, (uuid, char, rtype) in enumerate(spec):
            r = P + OFF_RPT + i * 12
            self.wr8(r + 1, 1)
            self.wr8(r + 3, char)
            self.wr8(r + 4, rtype)
            self.wr16(r + 6, uuid)
            self.wr8(r + 8, 0x10 + i)
            self.wr16(r + 10, cfg if rtype == 1 else 0)

    def set_all_cfg(self, value):
        for i, (uuid, char, rtype) in enumerate(self.reports_spec):
            r = P + OFF_RPT + i * 12
            if self.rd8(r + 1) == 1 and self.rd8(r + 4) == 1:
                self.wr16(r + 10, value)

    def set_cfg_for_char(self, char, value):
        for i in range(20):
            r = P + OFF_RPT + i * 12
            if self.rd8(r + 1) == 1 and self.rd8(r + 3) == char:
                self.wr16(r + 10, value)

    def set_bda(self, bda, srcb_bda=None):
        self.bda = bytes(bda)
        self.mu.mem_write(P + OFF_ADDR, self.bda)
        self.mu.mem_write(SRCB + 1, self.bda if srcb_bda is None else bytes(srcb_bda))

    def pre_subscribe_old(self, handles):
        self.registered.update(handles)

    def dev_entry(self):
        for i in range(32):
            e = DEV_TABLE + i * 16
            if self.rd64(e) == P:
                return e
        return None

    def dev_flags(self):
        e = self.dev_entry()
        if e is None:
            return None
        return self.rd8(e + 10), self.rd8(e + 11)

    def srv_entry(self):
        for i in range(32):
            e = SRV_TABLE + i * 16
            if self.rd64(e) == SRCB:
                return e
        return None

    def srv_pending(self):
        e = self.srv_entry()
        if e is None:
            return None
        return self.rd8(e + 8)

    # ----- returned-values helpers -----
    def _return_to_lr(self):
        self.mu.reg_write(UC_ARM64_REG_PC, self.mu.reg_read(UC_ARM64_REG_LR))

    # ----- simulated original function returns -----
    def _return_gatt_disc(self):
        self.gatt_disc_resume_hits += 1
        sp = self.mu.reg_read(UC_ARM64_REG_SP)
        self.mu.reg_write(UC_ARM64_REG_SP, sp + ORIGINAL_RETURN[0x63FE0])
        self._return_to_lr()

    def _return_open_cmpl(self):
        self.open_cmpl_resume_hits += 1
        sp = self.mu.reg_read(UC_ARM64_REG_SP)
        self.mu.reg_write(UC_ARM64_REG_SP, sp + ORIGINAL_RETURN[0x7EBF4])
        if self.open_cmpl_transition:
            self.wr8(P + OFF_STATE, 3)
        self._return_to_lr()

    def _return_hogp_disc(self):
        self.hogp_disc_resume_hits += 1
        sp = self.mu.reg_read(UC_ARM64_REG_SP)
        # bta_hh_le_gatt_disc_cmpl starts with stp x20,x19,[sp,#-32]!
        self.mu.reg_write(UC_ARM64_REG_X20, self.rd64(sp))
        self.mu.reg_write(UC_ARM64_REG_X19, self.rd64(sp + 8))
        self.mu.reg_write(UC_ARM64_REG_SP, sp + ORIGINAL_RETURN[0x7FFB8])
        self._return_to_lr()

    def _return_open_conn(self):
        self.last_open_conn_w8 = self.mu.reg_read(UC_ARM64_REG_X8) & 0xFF
        self._return_to_lr()

    def _return_close(self):
        self.clear_close_resume_hits += 1
        sp = self.mu.reg_read(UC_ARM64_REG_SP)
        self.resume_capture["close_sp_after_entry"] = sp
        self.mu.reg_write(UC_ARM64_REG_SP, sp + 0x50)
        self._return_to_lr()

    def _return_mark(self):
        self.resume_capture["mark_w8"] = self.mu.reg_read(UC_ARM64_REG_X8) & 0xFF
        self.resume_capture["mark_x19"] = self.mu.reg_read(UC_ARM64_REG_X19)
        self._return_to_lr()

    def _return_write_done(self):
        self.last_write_done_w0 = self.mu.reg_read(UC_ARM64_REG_X0) & 0xFFFFFFFF
        self._return_to_lr()

    def _return_guard(self, name, resume, adjust, data_index):
        self.pc_hits[resume] = self.pc_hits.get(resume, 0) + 1
        self.resume_capture[name] = {
            "args": [self.mu.reg_read(r) for r in (
                UC_ARM64_REG_X0,
                UC_ARM64_REG_X1,
                UC_ARM64_REG_X2,
                UC_ARM64_REG_X3,
                UC_ARM64_REG_X4,
                UC_ARM64_REG_X5,
                UC_ARM64_REG_X6,
                UC_ARM64_REG_X7,
            )],
            "sp": self.mu.reg_read(UC_ARM64_REG_SP),
            "data_index": data_index,
        }
        sp = self.mu.reg_read(UC_ARM64_REG_SP)
        self.mu.reg_write(UC_ARM64_REG_SP, sp + adjust)
        self._return_to_lr()

    # ----- HTC helper stubs -----
    def _stub_find_dev_conn(self):
        cid = self.mu.reg_read(UC_ARM64_REG_X0) & 0xFFFF
        ret = P if self.conn_id_valid and cid == self.rd16(P + OFF_CONN_ID) else 0
        self.mu.reg_write(UC_ARM64_REG_X0, ret)
        self._return_to_lr()

    def _stub_find_dev_bda(self):
        arg = self.mu.reg_read(UC_ARM64_REG_X0)
        ret = P if self.bda_lookup and bytes(self.mu.mem_read(arg, 6)) == self.bda else 0
        self.mu.reg_write(UC_ARM64_REG_X0, ret)
        self._return_to_lr()

    def _stub_gattc_find_srcb(self):
        arg = self.mu.reg_read(UC_ARM64_REG_X0)
        ret = (
            SRCB
            if self.gattc_lookup and bytes(self.mu.mem_read(arg, 6)) == self.rd8_bytes(SRCB + 1)
            else 0
        )
        self.mu.reg_write(UC_ARM64_REG_X0, ret)
        self._return_to_lr()

    def _stub_gattc_get_services(self):
        ret = SRCB + 0x800 if self.services_available else 0
        self.mu.reg_write(UC_ARM64_REG_X0, ret)
        self._return_to_lr()

    def rd8_bytes(self, a):
        return bytes(self.mu.mem_read(a, 6))

    def _stub_osi_free_reset(self):
        arg = self.mu.reg_read(UC_ARM64_REG_X0)
        self.osi_reset_calls.append(arg)
        self.wr64(arg, 0)
        self._return_to_lr()

    def _stub_dereg_input(self):
        self.input_dereg_calls += 1
        # HTC's real function removes report/boot CCCD subscriptions it knows
        # about; battery is deliberately left for the caller's explicit path.
        for i in range(20):
            r = P + OFF_RPT + i * 12
            if (
                self.rd8(r + 1) == 1
                and self.rd8(r + 4) == 1
                and self.rd16(r + 10) == 1
                and self.rd16(r + 6) in (0x2A4D, 0x2A22, 0x2A33)
            ):
                self.registered.discard(self.rd8(r + 3))
        self._return_to_lr()

    def _stub_srvc_search(self):
        p_data = self.mu.reg_read(UC_ARM64_REG_X0)
        cid = self.rd16(p_data)
        status = self.rd8(p_data + 2)
        self.srvc_calls += 1
        self.srvc_inputs.append((cid, status))
        if cid != self.rd16(P + OFF_CONN_ID) or status != 0:
            self._return_to_lr()
            return
        if self.srvc_populate:
            self.set_reports(self.reports_spec, cfg=0)
            self.wr8(P + OFF_CUR_SRVC, 0)
            self.wr8(P + OFF_CLT_CFG, 0)
        self._return_to_lr()

    def _stub_gatt_reg(self):
        gif = self.mu.reg_read(UC_ARM64_REG_X0)
        bda = self.mu.reg_read(UC_ARM64_REG_X1)
        handle = self.mu.reg_read(UC_ARM64_REG_X2) & 0xFFFF
        self.reg_attempts.append((gif, handle, bytes(self.mu.mem_read(bda, 6))))
        if handle in self.fail_handles:
            self.mu.reg_write(UC_ARM64_REG_X0, 5)
        else:
            self.registered.add(handle)
            self.mu.reg_write(UC_ARM64_REG_X0, 0)
        self._return_to_lr()

    def _stub_gatt_dereg(self):
        gif = self.mu.reg_read(UC_ARM64_REG_X0)
        bda = self.mu.reg_read(UC_ARM64_REG_X1)
        handle = self.mu.reg_read(UC_ARM64_REG_X2) & 0xFFFF
        self.dereg_attempts.append((gif, handle, bytes(self.mu.mem_read(bda, 6))))
        self.registered.discard(handle)
        self.mu.reg_write(UC_ARM64_REG_X0, 0)
        self._return_to_lr()

    # ----- instruction interception -----
    def _on_code(self, uc, address, size, user_data):
        if address == SENTINEL:
            self.returned = True
            uc.emu_stop()
            return
        action = self.actions.get(address)
        if action is not None:
            action()
            return
        helper = self.helpers.get(address)
        if helper is not None:
            helper()
            return

    def _on_invalid(self, uc, access, address, size, value, user_data):
        raise RuntimeError(
            f"invalid guest memory access={access} addr=0x{address:x} size={size} value=0x{value:x}"
        )

    # ----- call entry -----
    def call(self, address, args=(), x19=None, x8=None, x21=None, x23=None, x25=None):
        self.returned = False
        self.mu.reg_write(UC_ARM64_REG_SP, STACK_TOP)
        self.mu.reg_write(UC_ARM64_REG_LR, SENTINEL)
        for reg, value in (
            (UC_ARM64_REG_X0, args[0] if len(args) > 0 else 0),
            (UC_ARM64_REG_X1, args[1] if len(args) > 1 else 0),
            (UC_ARM64_REG_X2, args[2] if len(args) > 2 else 0),
            (UC_ARM64_REG_X3, args[3] if len(args) > 3 else 0),
            (UC_ARM64_REG_X4, args[4] if len(args) > 4 else 0),
            (UC_ARM64_REG_X5, args[5] if len(args) > 5 else 0),
            (UC_ARM64_REG_X6, args[6] if len(args) > 6 else 0),
            (UC_ARM64_REG_X7, args[7] if len(args) > 7 else 0),
        ):
            self.mu.reg_write(reg, value)
        if x19 is not None:
            self.mu.reg_write(UC_ARM64_REG_X19, x19)
        if x8 is not None:
            self.mu.reg_write(UC_ARM64_REG_X8, x8)
        if x21 is not None:
            self.mu.reg_write(UC_ARM64_REG_X21, x21)
        if x23 is not None:
            self.mu.reg_write(UC_ARM64_REG_X23, x23)
        if x25 is not None:
            self.mu.reg_write(UC_ARM64_REG_X25, x25)
        self.mu.reg_write(UC_ARM64_REG_PC, address)
        self.mu.emu_start(address, 0, timeout=0, count=2_000_000)
        if not self.returned:
            raise RuntimeError(
                f"guest did not return from 0x{address:x}; pc=0x{self.mu.reg_read(UC_ARM64_REG_PC):x}"
            )
        return self.mu.reg_read(UC_ARM64_REG_X0) & 0xFFFFFFFFFFFFFFFF

    # ----- high-level sequences using real patched entry points -----
    def call_mark(self):
        self.call(SYMBOLS["mark_srv_pending"], x19=SRCB, x8=1)

    def call_gatt_disc(self):
        self.call(SYMBOLS["gatt_disc_wrapper"], args=(CLCB,))

    def call_open_cmpl(self):
        self.call(SYMBOLS["open_cmpl_wrapper"], args=(P,))

    def call_hogp_disc(self, status):
        self.call(SYMBOLS["hogp_disc_wrapper"], args=(P, status))

    def call_write_done(self):
        return self.call(SYMBOLS["write_done_hook"], x19=P)

    def start_recovery(self, old_handles=(0x30, 0x31)):
        self.set_reports(self.reports_spec, cfg=1)
        self.wr64(P + OFF_RPT_MAP, HEAP)
        self.pre_subscribe_old(old_handles)
        self.call_mark()
        self.call_gatt_disc()


def check(cond, message):
    if not cond:
        raise AssertionError(message)


def test_normal_service_changed_and_register():
    e = Emu()
    e.start_recovery()
    check(e.srvc_calls == 1, "HTC srvc_search_cmpl should be called once")
    check(e.srvc_inputs == [(0x1234, 0)], "synthetic SEARCH_CMPL identity/status wrong")
    check(e.dev_flags() == (1, 0), "device should be in_progress=1, pending=0")
    check(e.srv_pending() == 0, "server pending must be consumed")
    check(e.registered == set(), "old HID and battery subscriptions must be removed")
    check(e.input_dereg_calls == 1, "HTC deregister_input_notif must be reused")
    check(e.osi_reset_calls == [P + OFF_RPT_MAP],
          "old report map must be freed via osi_free_and_reset")
    check(e.rd64(P + OFF_RPT_MAP) == 0, "report map pointer must be reset before rebuild")
    check(e.reg_attempts == [], "registration must wait for CCCD completion")
    check(e.rd16(P + OFF_RPT + 10) == 0, "rebuilt report starts with CCCD value 0")

    e.set_all_cfg(1)
    w0 = e.call_write_done()
    check(e.last_write_done_w0 == 0, "original w0=0 return must be preserved")
    check(w0 == 0, "write_done hook must return original zero")
    check(e.registered == {0x30, 0x31}, "battery and HID input must be registered")
    check([x[1] for x in e.reg_attempts] == [0x30, 0x31], "registration order changed")
    check(all(x[0] == 5 and x[2] == e.bda for x in e.reg_attempts), "wrong gatt_if or address")
    check(e.dev_flags() == (0, 0), "recovery flags must be cleared after success")
    check(e.rd8(P + OFF_CUR_SRVC) == 0 and e.rd8(P + OFF_CLT_CFG) == 0, "indices not reset")


def test_no_service_changed_no_recovery():
    e = Emu()
    e.call_gatt_disc()
    check(e.srvc_calls == 0, "unexpected recovery without Service Changed")
    check(e.dev_entry() is None, "unexpected recovery state")
    check(e.reg_attempts == [] and e.dereg_attempts == [], "unexpected GATT register calls")
    check(e.rd64(P + OFF_RPT_MAP) == HEAP, "existing cache must be untouched")


def test_discovery_gates_preserve_pending():
    e = Emu()
    e.call_mark()
    check(e.srv_pending() == 1, "mark did not set pending")

    for label, setup, restore in [
        ("transport != LE", lambda: e.wr8(CLCB + 8, 1), lambda: e.wr8(CLCB + 8, 2)),
        ("auto_update waiting", lambda: e.wr8(CLCB + 40, 1), lambda: e.wr8(CLCB + 40, 0)),
        ("server not idle", lambda: e.wr8(SRCB + 8, 1), lambda: e.wr8(SRCB + 8, 0)),
        ("HOGP not connected", lambda: e.wr8(P + OFF_STATE, 2), lambda: e.wr8(P + OFF_STATE, 3)),
        ("HOGP discovery active", lambda: e.wr8(P + OFF_DISC, 1), lambda: e.wr8(P + OFF_DISC, 0)),
    ]:
        setup()
        e.call_gatt_disc()
        check(e.srvc_calls == 0, f"recovery started while {label}")
        check(e.srv_pending() == 1, f"pending lost while {label}")
        restore()

    e.call_gatt_disc()
    check(e.srvc_calls == 1, "pending did not start after gates cleared")
    check(e.srv_pending() == 0, "pending was not consumed after start")


def test_conn_identity_failure_preserves_server_pending():
    e = Emu()
    e.call_mark()
    e.conn_id_valid = False
    e.call_gatt_disc()
    check(e.srvc_calls == 0, "recovery started without current conn identity")
    check(e.srv_pending() == 1, "server pending lost on identity failure")
    check(e.dev_entry() is None, "device state must not be allocated on identity failure")
    e.conn_id_valid = True
    e.call_gatt_disc()
    check(e.srvc_calls == 1 and e.srv_pending() == 0, "recovery did not resume")


def test_recovery_requires_live_gatt_services():
    e = Emu()
    e.services_available = False
    e.call_mark()
    e.call_gatt_disc()
    check(e.srvc_calls == 0, "recovery entered HTC search with NULL GATT services")
    check(e.dev_entry() is None, "recovery state allocated without GATT services")
    check(e.srv_pending() == 1, "server pending lost on NULL GATT services")
    check(e.input_dereg_calls == 0, "old subscriptions modified without GATT services")
    check(e.reg_attempts == [] and e.dereg_attempts == [], "GATT API called without services")
    e.services_available = True
    e.call_gatt_disc()
    check(e.srvc_calls == 1, "recovery did not resume after services became available")
    check(e.dev_flags() == (1, 0), "recovery state missing after retry")


def test_repeated_sc_while_recovery_in_progress():
    e = Emu()
    e.start_recovery()
    e.call_mark()
    e.call_gatt_disc()
    check(e.srvc_calls == 1, "second build must wait for current CCCD pass")
    check(e.dev_flags() == (1, 1), "repeat Service Changed must set pending")
    check(e.srv_pending() == 0, "server pending not consumed into HOGP pending")

    e.set_all_cfg(1)
    e.call_write_done()
    check(e.srvc_calls == 2, "pending Service Changed did not start a second pass")
    check(e.dev_flags() == (1, 0), "second pass should be in progress")
    check(e.reg_attempts == [], "registration ran before second CCCD pass completed")

    e.set_all_cfg(1)
    e.call_write_done()
    check(e.srvc_calls == 2, "duplicate pass was started unexpectedly")
    check(e.registered == {0x30, 0x31}, "second pass did not re-register inputs")
    check(len(e.reg_attempts) == 2, "notifications were registered more than once")
    check(e.dev_flags() == (0, 0), "pending flags not cleared on completion")


def test_cccd_failure_aborts_and_allows_retry():
    e = Emu()
    e.start_recovery()
    e.set_all_cfg(1)
    e.set_cfg_for_char(0x31, 0)
    e.call_write_done()
    check(e.reg_attempts == [], "registration ran after failed CCCD")
    check(e.registered == set(), "notification left active after CCCD failure")
    check(e.dev_flags() == (0, 0), "recovery state not cleared after CCCD failure")

    e.call_mark()
    e.call_gatt_disc()
    check(e.srvc_calls == 2, "later Service Changed was blocked by failed pass")


def test_registration_failure_rolls_back_successful_entries():
    e = Emu()
    e.start_recovery()
    e.set_all_cfg(1)
    e.fail_handles.add(0x31)
    e.call_write_done()
    check([x[1] for x in e.reg_attempts] == [0x30, 0x31], "unexpected registration attempts")
    check((5, 0x30, e.bda) in e.dereg_attempts, "successful battery registration not rolled back")
    check(e.registered == set(), "failed registration left notification active")
    check(e.dev_flags() == (0, 0), "recovery state not cleared after rollback")

    e.fail_handles.clear()
    e.call_mark()
    e.call_gatt_disc()
    e.set_all_cfg(1)
    e.reg_attempts.clear()
    e.call_write_done()
    check(e.registered == {0x30, 0x31}, "retry after failed registration did not succeed")


def test_battery_alone_does_not_count_as_recovery():
    e = Emu()
    e.reports_spec = [(0x2A19, 0x30, 1)]
    e.start_recovery(old_handles=(0x30,))
    e.set_all_cfg(1)
    e.call_write_done()
    check([x[1] for x in e.reg_attempts] == [0x30], "battery registration not attempted")
    check((5, 0x30, e.bda) in e.dereg_attempts, "battery-only attempt not rolled back")
    check(e.registered == set(), "battery-only subscription left active")
    check(e.dev_flags() == (0, 0), "battery-only attempt marked successful")


def test_protocol_mode_registration_semantics():
    for mode, expected, dereg_expected in [
        (0, {0x30, 0x31}, {0x32, 0x33}),  # REPORT mode
        (1, {0x30, 0x32, 0x33}, {0x31}),  # BOOT mode
    ]:
        e = Emu()
        e.reports_spec = list(REPORTS_MODE_MIX)
        e.wr8(P + OFF_MODE, mode)
        e.start_recovery(old_handles=(0x30, 0x31, 0x32, 0x33))
        e.set_all_cfg(1)
        e.call_write_done()
        check(e.registered == expected, f"mode {mode} registration set wrong: {e.registered}")
        check({x[1] for x in e.dereg_attempts} & dereg_expected == dereg_expected,
              f"mode {mode} did not deregister opposite-mode inputs")
        check(len(e.reg_attempts) == len(expected), f"mode {mode} registered a handle twice")


def test_stale_server_pointer_reuse_rejected():
    e = Emu()
    e.call_mark()
    check(e.srv_pending() == 1, "pending not marked")
    # The same GATT server slot is reused for a different Bluetooth address.
    e.set_bda(bytes([0x10, 0x11, 0x12, 0x13, 0x14, 0x15]))
    e.call_gatt_disc()
    check(e.srvc_calls == 0, "stale server pending triggered recovery for another address")
    check(e.srv_pending() == 0, "stale pending bit not cleared on BDA mismatch")
    check(e.dev_entry() is None, "unexpected recovery state after stale rejection")


def test_discovery_failure_cleanup_and_retry():
    for status in (7, 1, 0xFF):
        e = Emu()
        e.start_recovery()
        e.call_hogp_disc(status)
        check(e.dev_flags() == (0, 0), f"failure status {status} left in_progress")
        check(e.rd8(P + OFF_CUR_SRVC) == 0 and e.rd8(P + OFF_CLT_CFG) == 0,
              "indices not reset on discovery failure")
        e.call_mark()
        e.call_gatt_disc()
        check(e.srvc_calls == 2, f"retry blocked after failure status {status}")

    for status in (0, 8):
        e = Emu()
        e.start_recovery()
        e.call_hogp_disc(status)
        check(e.dev_flags() == (1, 0), f"success status {status} wrongly cleared recovery")


def test_normal_initial_open_preserves_report_map():
    e = Emu()
    e.wr8(P + OFF_STATE, 2)  # W4_CONN
    e.wr64(P + OFF_RPT_MAP, HEAP)
    e.mu.mem_write(HEAP, b"REPORT-MAP-283")
    e.open_cmpl_transition = True
    e.call_open_cmpl()
    check(e.open_cmpl_resume_hits == 1, "original open_cmpl body not resumed")
    check(e.srvc_calls == 0, "normal initial open unexpectedly triggered recovery")
    check(e.dev_entry() is None, "normal initial open created recovery state")
    check(e.rd64(P + OFF_RPT_MAP) == HEAP, "initial open cleared report map pointer")
    check(e.mu.mem_read(HEAP, 14) == b"REPORT-MAP-283", "report map bytes were modified")
    check(e.reg_attempts == [] and e.dereg_attempts == [], "normal initial open touched GATT registrations")


def test_initial_sc_pending_is_discarded_without_rebuild():
    e = Emu()
    e.wr8(P + OFF_STATE, 2)  # W4_CONN
    e.wr64(P + OFF_RPT_MAP, HEAP)
    e.mu.mem_write(HEAP, b"REPORT-MAP-283")
    e.call_mark()
    e.call_gatt_disc()
    check(e.srvc_calls == 0, "recovery started during W4_CONN")
    check(e.srv_pending() == 1, "pending lost during W4_CONN")

    e.open_cmpl_transition = True
    e.call_open_cmpl()
    check(e.open_cmpl_resume_hits == 1, "original open_cmpl body not resumed")
    check(e.srvc_calls == 0, "initial SC incorrectly launched post-open rebuild")
    check(e.srv_pending() == 0, "server pending not consumed by open_cmpl path")
    check(e.dev_entry() is None, "initial SC incorrectly entered recovery state")
    check(e.rd64(P + OFF_RPT_MAP) == HEAP, "initial SC cleared report map pointer")
    check(e.mu.mem_read(HEAP, 14) == b"REPORT-MAP-283", "initial SC modified report map bytes")
    check(e.reg_attempts == [] and e.dereg_attempts == [], "initial SC changed notification registrations")

    # A Service Changed arriving after the device is actually connected must
    # still trigger the normal GATT-rediscovery-driven HOGP recovery.
    e.call_mark()
    e.call_gatt_disc()
    check(e.srvc_calls == 1, "post-connection SC recovery was disabled")
    check(e.srv_pending() == 0, "post-connection pending was not consumed")
    check(e.dev_flags() == (1, 0), "post-connection recovery did not enter in_progress")


def test_initial_open_with_unfinished_discovery_remains_deferred():
    e = Emu()
    e.wr8(P + OFF_STATE, 2)
    e.call_mark()
    e.open_cmpl_transition = False  # models open_cmpl returning without state transition
    e.call_open_cmpl()
    check(e.srvc_calls == 0, "recovery started before HOGP open completed")
    check(e.srv_pending() == 1, "pending lost when open_cmpl did not complete")


def test_guard_accepts_current_and_rejects_stale_callbacks():
    e = Emu()
    pattern = {
        0: 0x1234,
        1: 0x11,
        2: 0x22,
        3: 0x33,
        4: 0x44,
        5: 0x55,
        6: 0x66,
        7: 0x77,
    }
    for name, (resume, adjust, data_index) in GATT_RESUME.items():
        guard = SYMBOLS[name]
        args = [pattern[i] for i in range(8)]
        args[data_index] = P
        e.call(guard, args=args)
        hit = e.pc_hits.get(resume, 0)
        check(hit == 1, f"{name} rejected current callback")
        cap = e.resume_capture[name]
        check(cap["args"] == args, f"{name} did not preserve callback arguments")
        check(cap["sp"] == STACK_TOP - adjust, f"{name} replayed wrong first instruction")
        check(e.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP, f"{name} stack imbalance")

        # Stale connection identity: helper lookup no longer maps to p_cb.
        e.conn_id_valid = False
        args2 = list(args)
        e.call(guard, args=args2)
        check(e.pc_hits.get(resume, 0) == hit, f"{name} accepted stale conn_id")
        check(e.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP, f"{name} stale path stack imbalance")
        e.conn_id_valid = True

        # Same conn_id but a callback data pointer from another device/table entry.
        args3 = list(args)
        args3[data_index] = P + 0x80
        e.call(guard, args=args3)
        check(e.pc_hits.get(resume, 0) == hit, f"{name} accepted wrong callback data pointer")
        check(e.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP, f"{name} wrong-data path stack imbalance")


def test_open_and_close_clear_recovery_flags():
    for name, spike, check_sp in [
        ("clear_on_open_conn", 0x7D550, False),
        ("clear_on_close", 0x80D9C, True),
    ]:
        e = Emu()
        e.wr64(DEV_TABLE, P)
        e.wr16(DEV_TABLE + 8, 0x1234)
        e.wr8(DEV_TABLE + 10, 1)
        e.wr8(DEV_TABLE + 11, 1)
        e.wr8(P + 42, 1)  # byte reloaded by relocated bta_hh_le_open_conn
        if check_sp:
            other_bda = bytes([0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5])
            e.wr64(SRV_TABLE, SRCB)
            e.wr8(SRV_TABLE + 8, 1)
            e.mu.mem_write(SRV_TABLE + 10, e.bda)
            e.wr64(SRV_TABLE + 16, SRCB + 0x100)
            e.wr8(SRV_TABLE + 24, 1)
            e.mu.mem_write(SRV_TABLE + 26, other_bda)
        e.call(SYMBOLS[name], args=(P,))
        check(e.rd64(DEV_TABLE) == P, "device pointer must be retained to avoid table holes")
        check(e.rd64(DEV_TABLE + 8) == 0, "connection flags not cleared")
        if check_sp:
            check(e.clear_close_resume_hits == 1, "close body did not resume")
            check(e.resume_capture["close_sp_after_entry"] == STACK_TOP - 0x50,
                  "close first instruction not relocated with correct stack")
            check(e.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP, "close stack imbalance")
            check(e.rd8(SRV_TABLE + 8) == 0, "close did not clear this device's server pending")
            check(e.rd8(SRV_TABLE + 24) == 1, "close cleared another device's server pending")
            check(e.mu.mem_read(SRV_TABLE + 26, 6) == other_bda,
                  "close modified another server entry BDA")
            check(e.mu.mem_read(SRV_TABLE + 10, 6) == e.bda,
                  "close modified server entry pointer/BDA data")
        else:
            check(e.last_open_conn_w8 == 1, "open_conn original first instruction not replayed")
            check(e.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP, "open_conn stack imbalance")


def test_descriptor_guard_accepts_pcb_and_report_entries():
    e = Emu()
    resume = 0x809E4
    guard = SYMBOLS["guard_read_report_descriptor_ccc_cb"]
    valid_data = [P, P + OFF_RPT, P + OFF_RPT + 19 * 12]
    for data in valid_data:
        args = [0x1234, 0x11, 0x22, 0x33, HEAP, data, 0x66, 0x77]
        e.call(guard, args=args)
        check(e.pc_hits.get(resume) == 1, f"descriptor guard rejected valid data 0x{data:x}")
        cap = e.resume_capture["guard_read_report_descriptor_ccc_cb"]
        check(cap["args"] == args, "descriptor guard did not preserve callback arguments")
        check(cap["sp"] == STACK_TOP, "descriptor guard stack changed on accepted path")
        e.pc_hits[resume] = 0

    invalid_data = [0, P + OFF_RPT + 20 * 12, P + OFF_RPT + 4, P + 0x100]
    for data in invalid_data:
        args = [0x1234, 0x11, 0x22, 0x33, HEAP, data, 0x66, 0x77]
        e.call(guard, args=args)
        check(e.pc_hits.get(resume, 0) == 0,
              f"descriptor guard accepted invalid data pointer 0x{data:x}")
        check(e.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP,
              "descriptor guard stale path stack imbalance")

    e.conn_id_valid = False
    e.call(guard, args=[0x1234, 0x11, 0x22, 0x33, HEAP, P, 0x66, 0x77])
    check(e.pc_hits.get(resume, 0) == 0, "descriptor guard accepted stale connection")


def test_mark_records_server_address_and_preserves_arguments():
    e = Emu()
    e.call_mark()
    ent = e.srv_entry()
    check(ent is not None, "mark did not allocate server entry")
    check(e.rd64(ent) == SRCB, "wrong server pointer stored")
    check(e.rd8(ent + 8) == 1, "pending bit not set")
    check(e.mu.mem_read(ent + 10, 6) == e.bda, "server BDA not recorded")
    check(e.resume_capture["mark_w8"] == 1, "original w8 value not preserved")
    check(e.resume_capture["mark_x19"] == SRCB, "x19 not preserved")
    check(e.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP, "mark stack imbalance")


class ReconnectEmu(Emu):
    """Real injected hooks with explicit native BTA task and callback boundaries."""
    def __init__(self):
        super().__init__()
        self.now = 10000
        self.timer = None
        self.searches = self.failures = self.cleans = 0
        self.link_alive = True
        self.att_active = False
        self.background_open = True
        self.log = []
        self.restart_inside_publication = False
        self.cache_available = False
        self.actions[0x7FD98] = lambda: self.resume_stack(0x30)
        self.actions[0x7D494] = self._return_to_lr
        self.helpers.update({
            0x6A2A0: lambda: self.reply(CLCB),
            0x1DBB18: self.live,
            0x24E7BC: lambda: self.reply(HEAP + 0x100),
            0x24F11C: self.arm,
            0x25CE70: lambda: self.reply(self.now),
            0x6482C: self.search,
            0x65F84: self.fail,
            0x69510: self.connected_close,
            0x1F3BB8: lambda: self.reply(int(self.att_active)),
            0x2E77C0: self.make_uuid,
            0x2E788C: self.equal_uuid,
            0x33F6C: self.trace,
            0x67258: lambda: self.reply(0),
            0x6362C: self.publish_cache,
            0x254404: lambda: self.reply(HEAP + 0x400),
            0x25447C: lambda: self.reply(0),
            0x2544E8: lambda: self.reply(HEAP + 0x500),
            0x254560: lambda: self.reply(0),
        })
        self.mu.mem_write(HEAP + 0x500, uuid.UUID("00001812-0000-1000-8000-00805f9b34fb").bytes + b"\x01")
        self.set_bda(bytes.fromhex("020000000001"))
        self.wr64(CLCB + 16, HEAP + 0x200)
        self.wr64(HEAP + 0x200, 0x7D3DC)
        self.wr16(CLCB, 0x1234)
        self.wr8(CLCB + 43, 2)
        self.open_cmpl_transition = True

    def reply(self, value):
        self.mu.reg_write(UC_ARM64_REG_X0, value)
        self._return_to_lr()

    def resume_stack(self, amount):
        self.mu.reg_write(UC_ARM64_REG_SP, self.mu.reg_read(UC_ARM64_REG_SP) + amount)
        self._return_to_lr()

    def live(self):
        check(self.mu.reg_read(UC_ARM64_REG_X0) == 5, "wrong HID GATT interface")
        check(self.mu.reg_read(UC_ARM64_REG_X3) == 2, "not LE")
        if self.link_alive:
            self.wr16(self.mu.reg_read(UC_ARM64_REG_X2), 0x1234)
        self.reply(int(self.link_alive))

    def arm(self):
        self.timer = (self.now + self.mu.reg_read(UC_ARM64_REG_X1),
                      self.mu.reg_read(UC_ARM64_REG_X2),
                      self.mu.reg_read(UC_ARM64_REG_X3))
        self._return_to_lr()

    def search(self):
        check(self.mu.reg_read(UC_ARM64_REG_X0) == CLCB, "wrong CLCB")
        check(self.rd64(self.mu.reg_read(UC_ARM64_REG_X1) + 8) == 0, "bad native request")
        check(self.rd8(P + OFF_DISC) == 1, "HID-only discovery bit missing")
        self.searches += 1
        self._return_to_lr()

    def fail(self):
        check(self.mu.reg_read(UC_ARM64_REG_X0) == 0x1234, "not closing the target GATT client")
        self.finish_failed_open()

    def connected_close(self):
        check(self.mu.reg_read(UC_ARM64_REG_X0) == CLCB, "not closing target CLCB")
        check(self.rd8(CLCB + 43) == 2, "stack close must stay in CONNECTED")
        check(self.mu.reg_read(UC_ARM64_REG_X1) == 0x1F08, "incorrect close event")
        hdr = self.mu.reg_read(UC_ARM64_REG_X2)
        check(self.rd16(hdr) == 0x1F08 and self.rd16(hdr + 6) == 0x1234, "incorrect close payload")
        self.finish_failed_open()

    def finish_failed_open(self):
        check(self.rd8(P + OFF_STATUS) == 7, "wrong SDP failure status")
        self.failures += 1
        self._return_to_lr()

    def clean(self):
        check(self.mu.reg_read(UC_ARM64_REG_X0) == 0x1234, "cleaned foreign queue")
        self.cleans += 1
        self._return_to_lr()

    def make_uuid(self):
        value = self.mu.reg_read(UC_ARM64_REG_X0)
        self.mu.reg_write(UC_ARM64_REG_X0, 0x0010000000000000 | ((value >> 8) << 16) | ((value & 255) << 24))
        self.mu.reg_write(UC_ARM64_REG_X1, 0xfb349b5f80000080)
        self._return_to_lr()

    def equal_uuid(self):
        a = self.mu.reg_read(UC_ARM64_REG_X0)
        b = self.mu.reg_read(UC_ARM64_REG_X1)
        self.reply(int(self.mu.mem_read(a, 16) == self.mu.mem_read(b, 16)))

    def trace(self):
        self.log.append(self.mu.reg_read(UC_ARM64_REG_X3))
        self._return_to_lr()

    def publish_cache(self):
        src = self.mu.reg_read(UC_ARM64_REG_X0)
        self.wr8(src + 8, 0)
        self.wr8(CLCB + 41, 0)
        self.services_available = self.cache_available
        if self.restart_inside_publication:
            # Model a reentrant discovery start during vendor fanout.
            gen = 0x5BD400 + 56
            self.wr64(gen, self.rd64(gen) + 1)
            self.wr8(src + 8, 4)
        self._return_to_lr()

    def _return_gatt_disc(self):
        self.wr8(CLCB + 41, 0)
        self.wr8(SRCB + 8, 0)
        self.services_available = self.cache_available and self.rd8(CLCB + 44) == 0
        super()._return_gatt_disc()

    def new_link(self):
        self.wr8(P + OFF_STATE, 2)
        self.wr8(P + OFF_DISC, 0)
        self.wr16(P + OFF_CONN_ID, 0x1234)
        payload = HEAP + 0x300
        self.wr16(payload + 2, 0x1234)
        self.call(0x7FD94, args=(P, payload))
        check(self.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP, "open veneer stack")

    def disc(self, status=0, real=True, src=SRCB):
        self.wr8(CLCB + 41, int(real))
        self.wr8(CLCB + 44, status)
        self.cache_available = True
        if real and not status:
            # Event originates from the peer's on-air discovery. Receipt does
            # not require conn_id=4 to have been the discovery owner.
            self.wr8(CLCB + 41, 0)
            self.call(SYMBOLS["reconnect_wire_done"], args=(src, 0))
        else:
            self.call(0x63FDC, args=(CLCB,))
        check(self.mu.reg_read(UC_ARM64_REG_SP) == STACK_TOP, "discovery veneer stack")

    def fire(self):
        self.now, fn, token = self.timer
        self.timer = None
        self.call(fn, args=(token,))

    def fill_hid(self):
        self.set_reports(REPORTS_DEFAULT, cfg=1)
        self.wr64(P + OFF_RPT_MAP, HEAP)
        self.wr16(P + 0x148, 283)
        self.wr64(P + 0x150, HEAP)
        self.wr8(P + OFF_DISC, 0)


def test_reconnect_live_sequence():
    e = ReconnectEmu()
    e.new_link()
    e.call(0x7EBF0, args=(P,))  # premature open, as on device at 20:53:10.631
    check(e.open_cmpl_resume_hits == 0 and e.timer is not None, "false open")
    e.now += 1135
    e.disc()                  # conn_id=4 completed at +1135 ms on device
    e.disc()                  # duplicate should not schedule another retry
    check(e.searches == 0, "synchronous reentry from disc_cmpl")
    e.fire()
    check(e.searches == 1 and e.cleans == 0, "expected one real search without destructive clean")
    e.fill_hid()
    e.call(0x7EBF0, args=(P,))
    e.fire()                  # stale init timeout after successful open
    check(e.open_cmpl_resume_hits == 1 and e.failures == 0, "healthy open lost")
    check(e.rd16(P + 0x148) == 283, "Report Map lost before BTIF GET_DSCP")


def test_reconnect_failed_or_missing_discovery_times_out():
    for disc in (None, (0x85, True), (0, False)):
        e = ReconnectEmu()
        e.new_link()
        e.call(0x7EBF0, args=(P,))
        if disc:
            e.disc(*disc)
        e.fire()
        check(e.searches == 0 and e.failures == 1, "bad discovery resurrected HID")
        e.disc()
        check(e.timer is None and e.open_cmpl_resume_hits == 0, "rescheduled a failed open")


def test_reconnect_missing_map_after_retry_fails():
    for call_open in (True, False):
        e = ReconnectEmu()
        e.new_link()
        e.disc()  # also cover real discovery just before the open gate
        e.call(0x7EBF0, args=(P,))
        e.fire()
        if call_open:
            e.wr8(P + OFF_DISC, 0)
            e.call(0x7EBF0, args=(P,))
        e.fire()
        check(e.searches == e.failures == 1, "missing Report Map should fail once")
        check(e.open_cmpl_resume_hits == 0, "missing Report Map was published")


def test_reconnect_stale_alarm_and_reused_connection_id():
    e = ReconnectEmu()
    e.new_link()
    e.call(0x7EBF0, args=(P,))
    e.disc()
    _, fn, old_token = e.timer
    e.mu.reg_write(UC_ARM64_REG_X20, P)
    e.mu.reg_write(UC_ARM64_REG_X9, 0xFFFF)
    e.call(0x7D490)
    check(e.rd16(P + OFF_CONN_ID) == 0xFFFF, "did not replay invalidation store")
    e.new_link()
    e.call(fn, args=(old_token,))
    check(e.searches == e.failures == 0, "old task affected reused conn_id")
    e.fill_hid()
    e.call(0x7EBF0, args=(P,))
    check(e.open_cmpl_resume_hits == 1, "valid cache fast path was blocked")


def test_reconnect_complete_cache_without_primary_hid_fails_before_search():
    e = ReconnectEmu()
    e.new_link()
    e.call(0x7EBF0, args=(P,))
    e.disc()
    e.wr8(HEAP + 0x510, 0)
    e.fire()
    check(e.searches == e.cleans == 0 and e.failures == 1, "no HID, no retry")


def test_reconnect_task_revalidates_link_and_respects_native_busy_queue():
    for reason in ("closed", "busy"):
        e = ReconnectEmu()
        e.new_link()
        e.call(0x7EBF0, args=(P,))
        e.disc()
        if reason == "closed":
            e.link_alive = False
        else:
            e.wr64(CLCB + 32, HEAP)
        e.fire()
        check(e.searches == e.cleans == e.failures == 0, "unsafe native search")
        if reason == "busy":
            for _ in range(100):
                if e.timer is not None:
                    e.fire()
            check(e.failures == 1 and e.searches == 0, "unbounded wait on busy GATT")


def test_temp_busy_then_drain_and_shared_discovery():
    e = ReconnectEmu()
    e.new_link()
    e.call(0x7EBF0, args=(P,))
    # No discovery-owner flag on HOGP CLCB: vendor publishes at shared SRCB.
    e.disc()
    e.att_active = True
    e.wr64(CLCB + 32, HEAP)
    e.fire()
    check(e.searches == 0 and e.failures == 0, "restarted over an active ATT operation")
    e.wr64(CLCB + 32, 0)
    e.fire()
    check(e.searches == 0, "ignored lower ATT inflight")
    e.att_active = False
    # Real read-only executing-set layout: one bucket, sentinel -> node.
    e.wr64(0x3E07F8, HEAP + 0x600)
    e.wr64(0x3E0800, 1)
    e.wr64(HEAP + 0x600, HEAP + 0x610)
    e.wr64(HEAP + 0x610, HEAP + 0x620)
    e.wr64(HEAP + 0x628, 0x1234)
    e.wr16(HEAP + 0x630, 0x1234)
    e.fire()
    check(e.searches == 0, "ignored HOGP executing flag despite lower ATT idle")
    e.wr64(0x3E0800, 0)
    e.fire()
    check(e.searches == 1 and e.failures == 0, "did not resume after real drain")
    e.fill_hid()
    e.call(0x7EBF0, args=(P,))
    check(e.log == [1, 2, 3, 4], "diagnostic path should be bounded and specific")


def test_foreign_publication_and_nested_restart_not_consumed():
    e = ReconnectEmu()
    e.new_link()
    e.call(0x7EBF0, args=(P,))
    e.disc(src=SRCB + 0x100)
    check(e.log == [1], "accepted another physical server")
    e.restart_inside_publication = True
    e.disc()
    check(e.log == [1], "accepted a superseded discovery generation")
    e.restart_inside_publication = False
    e.disc()
    e.fire()
    check(e.searches == 1, "latest discovery was lost")


def test_failed_attempt_keeps_background_and_next_open_works():
    e = ReconnectEmu()
    e.new_link()
    e.call(0x7EBF0, args=(P,))
    e.fire()
    check(e.failures == 1 and e.background_open, "failed attempt cancelled background")
    e.new_link()
    e.fill_hid()
    e.call(0x7EBF0, args=(P,))
    check(e.open_cmpl_resume_hits == 1, "next normal open was blocked")


def main():
    tests = [
        test_reconnect_live_sequence,
        test_reconnect_failed_or_missing_discovery_times_out,
        test_reconnect_missing_map_after_retry_fails,
        test_reconnect_stale_alarm_and_reused_connection_id,
        test_reconnect_complete_cache_without_primary_hid_fails_before_search,
        test_reconnect_task_revalidates_link_and_respects_native_busy_queue,
        test_temp_busy_then_drain_and_shared_discovery,
        test_foreign_publication_and_nested_restart_not_consumed,
        test_failed_attempt_keeps_background_and_next_open_works,
        test_normal_service_changed_and_register,
        test_no_service_changed_no_recovery,
        test_discovery_gates_preserve_pending,
        test_conn_identity_failure_preserves_server_pending,
        test_recovery_requires_live_gatt_services,
        test_repeated_sc_while_recovery_in_progress,
        test_cccd_failure_aborts_and_allows_retry,
        test_registration_failure_rolls_back_successful_entries,
        test_battery_alone_does_not_count_as_recovery,
        test_protocol_mode_registration_semantics,
        test_stale_server_pointer_reuse_rejected,
        test_discovery_failure_cleanup_and_retry,
        test_normal_initial_open_preserves_report_map,
        test_initial_sc_pending_is_discarded_without_rebuild,
        test_initial_open_with_unfinished_discovery_remains_deferred,
        test_guard_accepts_current_and_rejects_stale_callbacks,
        test_descriptor_guard_accepts_pcb_and_report_entries,
        test_open_and_close_clear_recovery_flags,
        test_mark_records_server_address_and_preserves_arguments,
    ]
    failures = 0
    for test in tests:
        try:
            test()
            print("PASS", test.__name__)
        except Exception as exc:
            failures += 1
            print("FAIL", test.__name__, repr(exc))
    print(f"TOTAL {len(tests)} PASS {len(tests) - failures} FAIL {failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
