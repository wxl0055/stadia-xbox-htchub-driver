#!/usr/bin/env python3
"""Static verification of the local HTC libbluetooth_qti.so patch.

Checks ELF mapping, all 20 relocated instruction/branch sites, the injected
AArch64 control-flow targets, dynamic metadata preservation, and performs a
byte-for-byte reconstruction of the expected candidate from the original.
"""

import hashlib
import os
import struct
import sys
from pathlib import Path

from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
from capstone.arm64_const import ARM64_OP_IMM
from elftools.elf.elffile import ELFFile
from elftools.elf.sections import SymbolTableSection

BASE = Path(__file__).resolve().parents[1]
ORIGINAL = Path(os.environ["HOGP_STOCK"])
CANDIDATE = BASE / "work/libbluetooth_qti.localpatch.so"
RECOVERY = BASE / "patch-src/recovery.elf"
RECOVERY_BIN = BASE / "patch-src/recovery.bin"
ORIG_SHA = "ae0109fcc20262be60975d487ea10f27ea8e192886fd55865b99b8d39774ebf2"

RX_VADDR = 0x13000
RX_FILESZ = 0x39E1CC
RW_VADDR = 0x3C6410
RW_FILESZ = 0xA782
RW_MEMSZ = 0x1F7070
CODE_VADDR = 0x3AF700
CODE_FOFF = 0x39C700
CODE_LEN = 0x1ACC
DEV_TABLE = 0x5BD000
SRV_TABLE = 0x5BD200
TABLES_END = 0x5BD480
CALL_SITES = {0x63AA8: ("reconnect_wire_start", 0x94000DEC, 0x67258, 0x10),
              0x67A80: ("reconnect_wire_done", 0x97FFEEEB, 0x6362C, 0x38)}
BSS_ADDR = 0x3D0BA0
BSS_SIZE = TABLES_END - BSS_ADDR

ORIGINAL_WORDS = {
    0x63FDC: 0xD10103FF,  # sub sp,sp,#0x40
    0x7EBF0: 0xD10203FF,  # sub sp,sp,#0x80
    0x7D54C: 0x3940A808,  # ldrb w8,[x0,#42]
    0x7FFB4: 0xA9BE4FF4,  # stp x20,x19,[sp,#-32]!
    0x80D98: 0xD10143FF,  # sub sp,sp,#0x50
    0x7F1B0: 0x2A1F03E0,  # mov w0,wzr
    0x64D80: 0x3900B668,  # strb w8,[x19,#45]
    0x809E0: 0x79400088,  # ldrh w8,[x4]
    0x7F24C: 0xF81D0FF5,  # str x21,[sp,#-48]!
    0x7F544: 0xD10103FF,  # sub sp,sp,#0x40
    0x7F7A8: 0xD10103FF,  # sub sp,sp,#0x40
    0x82338: 0xD101C3FF,  # sub sp,sp,#0x70
    0x83A80: 0xD10143FF,  # sub sp,sp,#0x50
    0x83FDC: 0xD101C3FF,  # sub sp,sp,#0x70
    0x858BC: 0xF81C0FF7,  # str x23,[sp,#-64]!
    0x859A4: 0xF81B0FF9,  # str x25,[sp,#-80]!
    0x85B8C: 0xF81C0FF7,  # str x23,[sp,#-64]!
    0x85C98: 0xF81B0FF9,  # str x25,[sp,#-80]!
    0x7FD94: 0xD100C3FF,  # sub sp,sp,#0x30
    0x7D490: 0x7902B289, # strh w9,[x20,#344]
}

PATCH_TARGETS = {
    0x63FDC: "gatt_disc_wrapper",
    0x64D80: "mark_srv_pending",
    0x809E0: "guard_read_report_descriptor_ccc_cb",
    0x7D54C: "clear_on_open_conn",
    0x7EBF0: "open_cmpl_wrapper",
    0x7F1B0: "write_done_hook",
    0x7F24C: "guard_write_rpt_ctl_cfg_cb",
    0x7F544: "guard_write_proto_mode_cb",
    0x7F7A8: "guard_get_protocol_mode_cb",
    0x7FFB4: "hogp_disc_wrapper",
    0x80D98: "clear_on_close",
    0x82338: "guard_read_report_cb",
    0x83A80: "guard_write_report_cb",
    0x83FDC: "guard_write_scpp_cb",
    0x858BC: "guard_read_hid_info_cb",
    0x859A4: "guard_read_hid_report_map_cb",
    0x85B8C: "guard_read_ext_rpt_ref_desc_cb",
    0x85C98: "guard_read_report_ref_desc_cb",
    0x7FD94: "reconnect_open_entry",
    0x7D490: "reconnect_close_evt",
}

WRAPPER_RESUMES = {
    "gatt_disc_wrapper": 0x63FE0,
    "open_cmpl_wrapper": 0x7EBF4,
    "hogp_disc_wrapper": 0x7FFB8,
    "clear_on_open_conn": 0x7D550,
    "clear_on_close": 0x80D9C,
    "write_done_hook": 0x7F1B4,
    "mark_srv_pending": 0x64D84,
    "reconnect_open_entry": 0x7FD98,
    "reconnect_close_evt": 0x7D494,
}

# Assembly labels in recovery.elf do not carry DWARF/symbol sizes. These are
# the exact extents of the non-overlapping wrapper blocks, ending at the next
# top-level entry. Guard blocks are all 0x54 bytes.
WRAPPER_SIZES = {
    "gatt_disc_wrapper": 0x28,
    "open_cmpl_wrapper": 0x44,
    "hogp_disc_wrapper": 0x34,
    "clear_on_open_conn": 0x38,
    "clear_on_close": 0x7C,
    "write_done_hook": 0x20,
    "mark_srv_pending": 0x70,
    "reconnect_open_entry": 0x20,
    "reconnect_close_evt": 0x2C,
}

GUARD_RESUMES = {
    "guard_write_rpt_ctl_cfg_cb": 0x7F250,
    "guard_write_proto_mode_cb": 0x7F548,
    "guard_get_protocol_mode_cb": 0x7F7AC,
    "guard_read_report_cb": 0x8233C,
    "guard_write_report_cb": 0x83A84,
    "guard_write_scpp_cb": 0x83FE0,
    "guard_read_hid_info_cb": 0x858C0,
    "guard_read_hid_report_map_cb": 0x859A8,
    "guard_read_ext_rpt_ref_desc_cb": 0x85B90,
    "guard_read_report_ref_desc_cb": 0x85C9C,
    "guard_read_report_descriptor_ccc_cb": 0x809E4,
}

HELPER_TARGETS = {
    0x7D5A4,
    0x7D74C,
    0x8007C,
    0x7EAE0,
    0x251748,
    0x66480,
    0x66AAC,
    0x6A8BC,
    0x66128,
    0x6A2A0, 0x1DBB18, 0x24E7BC, 0x24F11C, 0x25CE70,
    0x6482C, 0x65F84, 0x69510, 0x1F3BB8, 0x2E77C0, 0x2E788C, 0x33F6C,
    0x254404, 0x25447C, 0x2544E8, 0x254560,
}
HELPER_ADDR_FIND_CONN = 0x7D5A4

EXPECTED_EXTERNAL = (
    set(WRAPPER_RESUMES.values()) | set(GUARD_RESUMES.values()) | HELPER_TARGETS
    | {native for _, _, native, _ in CALL_SITES.values()}
)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def decode_branch(pc, word):
    if (word & 0xFC000000) != 0x14000000:
        raise AssertionError(f"0x{pc:x} is not an AArch64 B instruction: 0x{word:08x}")
    imm = word & 0x03FFFFFF
    if imm & 0x02000000:
        imm -= 0x04000000
    return pc + (imm << 2)


def branch_word(pc, target):
    delta = target - pc
    if delta % 4 or not (-(1 << 27) <= delta < (1 << 27)):
        raise AssertionError(f"branch out of range: 0x{pc:x} -> 0x{target:x}")
    return 0x14000000 | ((delta >> 2) & 0x03FFFFFF)


def load_symbols(elf):
    symtab = elf.get_section_by_name(".symtab")
    if not isinstance(symtab, SymbolTableSection):
        raise AssertionError("no .symtab")
    return {sym.name: sym for sym in symtab.iter_symbols() if sym.name}


def segment_by_vaddr(elf, vaddr):
    for seg in elf.iter_segments():
        if seg["p_type"] == "PT_LOAD" and int(seg["p_vaddr"]) == vaddr:
            return seg
    raise AssertionError(f"no PT_LOAD at 0x{vaddr:x}")


def section_header_offset(data, elf, name):
    e_shoff = struct.unpack_from("<Q", data, 40)[0]
    e_shentsize = struct.unpack_from("<H", data, 58)[0]
    for i, sec in enumerate(elf.iter_sections()):
        if sec.name == name:
            return e_shoff + i * e_shentsize
    raise AssertionError(f"no section {name}")


class Disassembler:
    def __init__(self, base, blob):
        self.base = base
        self.blob = blob
        self.md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
        self.md.detail = True

    def disasm(self, va, size):
        return list(self.md.disasm(self.blob[va - self.base : va - self.base + size], va))

    def external_targets(self, va, size):
        out = []
        for insn in self.disasm(va, size):
            if insn.mnemonic in ("br", "blr", "ret", "nop"):
                continue
            if not insn.operands:
                continue
            if (insn.mnemonic in ("b", "bl", "cbz", "cbnz", "tbz", "tbnz")
                    or insn.mnemonic.startswith("b.")):
                op = insn.operands[-1]
                if op.type == ARM64_OP_IMM:
                    target = op.imm & 0xFFFFFFFFFFFFFFFF
                    if not (CODE_VADDR <= target < CODE_VADDR + CODE_LEN):
                        out.append(target)
        return out


def main():
    original = ORIGINAL.read_bytes()
    candidate = CANDIDATE.read_bytes()
    recovery_bin = RECOVERY_BIN.read_bytes()
    checks = []

    def ok(cond, label, detail=""):
        if not cond:
            raise AssertionError(f"{label}: {detail}")
        checks.append(label)

    ok(sha(original) == ORIG_SHA, "original SHA-256 unchanged")
    ok(len(original) == len(candidate) == 0x3C69B8, "input and candidate file size unchanged")
    ok(len(recovery_bin) == CODE_LEN, "injected binary length", hex(len(recovery_bin)))
    ok(all(b == 0 for b in original[CODE_FOFF : CODE_FOFF + CODE_LEN]),
       "injection destination was an unused zero-filled file gap")

    with open(ORIGINAL, "rb") as f:
        oe = ELFFile(f)
        orig_rx = segment_by_vaddr(oe, RX_VADDR)
        orig_rw = segment_by_vaddr(oe, RW_VADDR)
        orig_bss_hdr = section_header_offset(original, oe, ".bss")
        orig_phoff = int(oe.header["e_phoff"])
        orig_phentsize = int(oe.header["e_phentsize"])
    cf = open(CANDIDATE, "rb")
    ce = ELFFile(cf)
    can_rx = segment_by_vaddr(ce, RX_VADDR)
    can_rw = segment_by_vaddr(ce, RW_VADDR)
    can_bss = ce.get_section_by_name(".bss")
    with open(RECOVERY, "rb") as f:
        re = ELFFile(f)
        rsym = load_symbols(re)
        rtext = re.get_section_by_name(".text")
        rtext_bytes = rtext.data()
        rtext_va = int(rtext["sh_addr"])
    rd = Disassembler(rtext_va, rtext_bytes)

    ok(int(can_rx["p_offset"]) == 0, "RX file offset remains zero")
    ok(int(can_rx["p_filesz"]) == int(can_rx["p_memsz"]) == RX_FILESZ,
       "RX LOAD extended to include injected code")
    ok(int(can_rw["p_offset"]) == 0x3A6410 and int(can_rw["p_filesz"]) == RW_FILESZ,
       "RW file payload unchanged")
    ok(int(can_rw["p_memsz"]) == RW_MEMSZ, "RW LOAD BSS extension exact")
    ok(int(can_bss["sh_addr"]) == BSS_ADDR and int(can_bss["sh_size"]) == BSS_SIZE,
       "BSS section metadata covers zero-initialized tables")
    ok(CODE_VADDR >= RX_VADDR and CODE_VADDR + CODE_LEN == RX_VADDR + RX_FILESZ,
       "injected code at end of RX LOAD")
    ok(CODE_FOFF + CODE_LEN <= int(can_rw["p_offset"]), "injected code does not overlap RW file data")
    ok(RX_VADDR + RX_FILESZ <= RW_VADDR, "RX and RW virtual mappings do not overlap")
    ok(DEV_TABLE >= RW_VADDR + RW_FILESZ and SRV_TABLE >= DEV_TABLE,
       "state tables are in BSS zero-fill, not file data")
    ok(SRV_TABLE + 32 * 16 == 0x5BD400 and
       int(rsym["reconnect_state_slot"]["st_value"]) == 0x5BD400 and
       0x5BD400 + 128 == TABLES_END <= RW_VADDR + RW_MEMSZ,
       "state tables fit in extended RW mapping")

    # The injected section is executed from a file gap, not from the original
    # .text section metadata. Verify bytes and section identity.
    ok(bytes(rtext_bytes) == recovery_bin, "recovery.elf .text equals recovery.bin")
    ok(candidate[CODE_FOFF : CODE_FOFF + CODE_LEN] == recovery_bin,
       "candidate contains the exact injected code bytes")
    ok(int(can_rx["p_filesz"]) == CODE_FOFF + CODE_LEN,
       "RX filesz ends exactly after injected code")

    # No unresolved symbols or dynamic relocation dependency in the injected ELF.
    undef = [s.name for s in rsym.values() if s["st_shndx"] == "SHN_UNDEF"]
    ok(undef == [], "injected ELF has no undefined symbols", repr(undef))
    ok(not re.get_section_by_name(".rela.dyn") and not re.get_section_by_name(".rela.plt"),
       "injected ELF has no dynamic relocations")
    ok(re.get_section_by_name(".rodata") is None and re.get_section_by_name(".data") is None
       and re.get_section_by_name(".bss") is None,
       "injected ELF is self-contained .text only")

    # Relocated first instructions and resume points.
    for wrapper, resume in WRAPPER_RESUMES.items():
        sym = rsym[wrapper]
        va = int(sym["st_value"])
        size = WRAPPER_SIZES[wrapper]
        targets = rd.external_targets(va, size)
        ok(set(targets) == {resume}, f"{wrapper} external target is exactly its resume",
           repr(targets))
        ok(resume in targets, f"{wrapper} resumes at original+4", hex(resume))
        code = rtext_bytes[va - rtext_va : va - rtext_va + size]
        ok(struct.pack("<I", ORIGINAL_WORDS[resume - 4]) in code,
           f"{wrapper} re-executes exact original first instruction")

    for guard, resume in GUARD_RESUMES.items():
        sym = rsym[guard]
        va = int(sym["st_value"])
        size = (
            rtext_va + len(rtext_bytes) - va
            if guard == "guard_read_report_descriptor_ccc_cb"
            else 0x54
        )
        targets = rd.external_targets(va, size)
        ok(set(targets) == {HELPER_ADDR_FIND_CONN, resume},
           f"{guard} external targets are conn lookup and resume", repr(targets))
        ok(HELPER_ADDR_FIND_CONN in targets, f"{guard} calls verified conn lookup")
        ok(resume in targets, f"{guard} resumes at original+4", hex(resume))
        code = rtext_bytes[va - rtext_va : va - rtext_va + size]
        ok(struct.pack("<I", ORIGINAL_WORDS[resume - 4]) in code,
           f"{guard} replays exact original first instruction")

    # All external branch targets must be in the reviewed HTC helper/resume set.
    overall = rd.external_targets(rtext_va, len(rtext_bytes))
    ok(set(overall) == EXPECTED_EXTERNAL,
       "external branch targets exactly match reviewed HTC helpers/resumes",
       f"missing={sorted(EXPECTED_EXTERNAL - set(overall))} extra={sorted(set(overall) - EXPECTED_EXTERNAL)}")
    ok(all(i.mnemonic not in ("br", "blr") for i in rd.disasm(rtext_va, len(rtext_bytes))),
       "no indirect branches or calls in injected code")

    # Every original patch site must still hold its reviewed instruction.
    for va, word in ORIGINAL_WORDS.items():
        got = struct.unpack_from("<I", original, va - RX_VADDR)[0]
        ok(got == word, f"original first word at 0x{va:x}", f"got 0x{got:08x}")

    # Each patched site branches to its intended injected entry.
    for va, name in PATCH_TARGETS.items():
        word = struct.unpack_from("<I", candidate, va - RX_VADDR)[0]
        target = int(rsym[name]["st_value"])
        ok(decode_branch(va, word) == target, f"patch branch 0x{va:x} -> {name}")
        ok(word & 0xFC000000 == 0x14000000, f"patch site 0x{va:x} is AArch64 B")
    for va, (name, original_word, native, size) in CALL_SITES.items():
        off = va - RX_VADDR
        ok(struct.unpack_from("<I", original, off)[0] == original_word,
           f"original native BL at 0x{va:x}")
        word = struct.unpack_from("<I", candidate, off)[0]
        target = int(rsym[name]["st_value"])
        ok(word == (branch_word(va, target) | 0x80000000), f"patched BL -> {name}")
        ok(rd.external_targets(target, size) == [native], f"{name} keeps native action")

    # Reconstruct the whole candidate from the original and exactly the reviewed
    # changes; any additional byte difference fails the build.
    expected = bytearray(original)
    struct.pack_into("<Q", expected, orig_phoff + orig_phentsize + 32, RX_FILESZ)
    struct.pack_into("<Q", expected, orig_phoff + orig_phentsize + 40, RX_FILESZ)
    struct.pack_into("<Q", expected, orig_phoff + 2 * orig_phentsize + 40, RW_MEMSZ)
    struct.pack_into("<Q", expected, orig_bss_hdr + 32, BSS_SIZE)
    expected[CODE_FOFF : CODE_FOFF + CODE_LEN] = recovery_bin
    for va, name in PATCH_TARGETS.items():
        struct.pack_into("<I", expected, va - RX_VADDR,
                         branch_word(va, int(rsym[name]["st_value"])))
    for va, (name, _, _, _) in CALL_SITES.items():
        struct.pack_into("<I", expected, va - RX_VADDR,
                         branch_word(va, int(rsym[name]["st_value"])) | 0x80000000)
    if bytes(expected) != candidate:
        first = next(i for i, (a, b) in enumerate(zip(expected, candidate)) if a != b)
        raise AssertionError(
            f"candidate differs from reviewed change set at file offset 0x{first:x}"
        )
    ok(candidate == bytes(expected), "candidate is exactly original + reviewed changes")

    # Dynamic metadata sections are identical by the whole-file proof above;
    # assert the important ones explicitly for an auditable report.
    protected = [
        ".dynsym", ".dynstr", ".dynamic", ".rela.dyn", ".gnu_debugdata",
        ".note.android.ident", ".note.gnu.build-id", ".text", ".rodata",
        ".eh_frame_hdr",
    ]
    with open(ORIGINAL, "rb") as f:
        oe2 = ELFFile(f)
        for name in protected:
            a = oe2.get_section_by_name(name)
            b = ce.get_section_by_name(name)
            ok(a is not None and b is not None, f"section {name} present")
            ad = a.data()
            bd = b.data()
            if name == ".text":
                # Only the 17 branch words may differ in .text.
                if len(ad) != len(bd):
                    raise AssertionError(".text size changed")
                diffs = sum(1 for x, y in zip(ad, bd) if x != y)
                ok(diffs <= 4 * (len(PATCH_TARGETS) + len(CALL_SITES)),
                   ".text differs only at reviewed patch words", f"diffs={diffs}")
            else:
                ok(ad == bd, f"section {name} byte-identical")

    print("VERIFY_PATCH_PASS")
    print("ORIGINAL_SHA256", sha(original))
    print("CANDIDATE_SHA256", sha(candidate))
    print("FILE_SIZE", len(candidate))
    print("CODE_VADDR", hex(CODE_VADDR), "FILE_OFF", hex(CODE_FOFF), "LEN", hex(CODE_LEN))
    print("PATCH_SITES", len(PATCH_TARGETS))
    print("GUARD_SITES", len(GUARD_RESUMES))
    print("EXTERNAL_TARGETS", len(EXPECTED_EXTERNAL))
    print("CHECKS", len(checks))
    return 0


if __name__ == "__main__":
    sys.exit(main())
