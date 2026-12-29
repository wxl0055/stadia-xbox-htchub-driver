import os
from pathlib import Path
import struct, hashlib, subprocess, sys
W=Path(__file__).resolve().parents[1]
src=Path(os.environ["HOGP_STOCK"])
dst=W/'work/libbluetooth_qti.localpatch.so'
binpath=W/'patch-src/recovery.bin'
elf=W/'patch-src/recovery.elf'
nm=os.environ["HOGP_NM"]
ORIG_SHA='ae0109fcc20262be60975d487ea10f27ea8e192886fd55865b99b8d39774ebf2'
CODE_VADDR=0x3af700
CODE_FOFF=0x39c700
RX_END_OLD=0x39c61c
RW_VADDR=0x3c6410
RW_MEMSZ_OLD=0x1f68ca
RW_FILE_OFF=0x3a6410
RW_FILESZ_OLD=0xa782
TABLES_END=0x5bd480
BSS_ADDR=0x3d0ba0
BSS_END=TABLES_END
GAP_START=0x39c61c
GAP_END=0x3a6410
PATCHES={
 0x63fdc:'gatt_disc_wrapper',
 0x7ebf0:'open_cmpl_wrapper',
 0x7ffb4:'hogp_disc_wrapper',
 0x7d54c:'clear_on_open_conn',
 0x80d98:'clear_on_close',
 0x7f1b0:'write_done_hook',
 0x64d80:'mark_srv_pending',
 0x7f24c:'guard_write_rpt_ctl_cfg_cb',
 0x7f544:'guard_write_proto_mode_cb',
 0x7f7a8:'guard_get_protocol_mode_cb',
 0x82338:'guard_read_report_cb',
 0x83a80:'guard_write_report_cb',
 0x83fdc:'guard_write_scpp_cb',
 0x858bc:'guard_read_hid_info_cb',
 0x859a4:'guard_read_hid_report_map_cb',
 0x85b8c:'guard_read_ext_rpt_ref_desc_cb',
 0x85c98:'guard_read_report_ref_desc_cb',
 0x809e0:'guard_read_report_descriptor_ccc_cb',
 0x7fd94:'reconnect_open_entry',
 0x7d490:'reconnect_close_evt',
}
CALL_PATCHES={0x63aa8:('reconnect_wire_start',0x94000dec),
              0x67a80:('reconnect_wire_done',0x97ffeeeb)}
needed=set(PATCHES.values())|{s for s,_ in CALL_PATCHES.values()}
def bword(pc,target):
    d=target-pc
    if d%4 or not (-(1<<27) <= d <= (1<<27)-4): raise ValueError((hex(pc),hex(target),hex(d)))
    return 0x14000000 | ((d>>2)&0x03ffffff)
# Resolve injected labels from the linked recovery ELF.
out=subprocess.check_output([nm,str(elf)],text=True)
syms={}
for l in out.splitlines():
    p=l.split()
    if len(p)>=3 and p[2] in needed: syms[p[2]]=int(p[0],16)
missing=needed-syms.keys()
if missing: raise SystemExit('missing injected symbols: '+str(missing))
# Require all symbol values to lie in the RX code range that will be mapped.
blob=binpath.read_bytes(); code_len=len(blob)
if not blob or len(blob)>GAP_END-CODE_FOFF: raise SystemExit('bad injection size')
if CODE_FOFF % 4 or code_len % 4: raise SystemExit('unaligned injection')
data=bytearray(src.read_bytes())
if hashlib.sha256(data).hexdigest()!=ORIG_SHA: raise SystemExit('original SHA mismatch')
# Program headers.
e_phoff=struct.unpack_from('<Q',data,32)[0]; e_phentsize=struct.unpack_from('<H',data,54)[0]; e_phnum=struct.unpack_from('<H',data,56)[0]
ph=[]
for i in range(e_phnum):
    off=e_phoff+i*e_phentsize
    ph.append(list(struct.unpack_from('<IIQQQQQQ',data,off))+[off])
loads=[p for p in ph if p[0]==1]
rx=[p for p in loads if p[1]&1 and p[1]&4][0]
rw=[p for p in loads if p[1]&2][0]
assert rx[2]==0 and rx[3]==0x13000 and rx[5]==RX_END_OLD, rx
assert rw[2]==RW_FILE_OFF and rw[3]==RW_VADDR and rw[5]==RW_FILESZ_OLD and rw[6]==RW_MEMSZ_OLD, rw
# Put code in unused file gap after the original RX segment and extend RX LOAD.
if any(data[CODE_FOFF:CODE_FOFF+code_len]): raise SystemExit('code destination gap is not empty')
data[CODE_FOFF:CODE_FOFF+code_len]=blob
rx_new_filesz=CODE_FOFF+code_len
struct.pack_into('<QQ',data,rx[8]+32,rx_new_filesz,rx_new_filesz)
# Extend RW BSS into unused virtual space after the existing image for recovery tables.
rw_new_memsz=TABLES_END-RW_VADDR
if rw_new_memsz<=RW_MEMSZ_OLD: raise SystemExit('bad table location')
struct.pack_into('<Q',data,rw[8]+40,rw_new_memsz)
# Extend .bss section metadata to include the zero-filled state tables.
e_shoff=struct.unpack_from('<Q',data,40)[0]; e_shentsize=struct.unpack_from('<H',data,58)[0]; e_shnum=struct.unpack_from('<H',data,60)[0]
bss_count=0
for i in range(e_shnum):
    off=e_shoff+i*e_shentsize
    if struct.unpack_from('<I',data,off+4)[0]==8: # SHT_NOBITS
        addr=struct.unpack_from('<Q',data,off+16)[0]
        if addr==BSS_ADDR:
            struct.pack_into('<Q',data,off+32,BSS_END-BSS_ADDR); bss_count+=1
if bss_count!=1: raise SystemExit('bss section not uniquely identified')
# Patch branch instructions in original text.
for va,sym in PATCHES.items():
    foff=va-0x13000; target=syms[sym]
    struct.pack_into('<I',data,foff,bword(va,target))
for va,(sym,original) in CALL_PATCHES.items():
    foff=va-0x13000
    if struct.unpack_from('<I',data,foff)[0]!=original: raise SystemExit('native call word mismatch')
    struct.pack_into('<I',data,foff,bword(va,syms[sym])|0x80000000)
# Validate ELF headers and code.
assert struct.unpack_from('<Q',data,e_phoff+1*e_phentsize+32)[0]==rx_new_filesz
assert struct.unpack_from('<Q',data,40)[0]==e_shoff
assert data[CODE_FOFF:CODE_FOFF+code_len]==blob
if CODE_FOFF+code_len>GAP_END: raise SystemExit('code overlaps next load')
dst.write_bytes(data)
print('ORIGINAL_SHA256',hashlib.sha256(src.read_bytes()).hexdigest())
print('PATCHED_SHA256',hashlib.sha256(data).hexdigest())
print('CODE_VADDR',hex(CODE_VADDR),'FILE_OFF',hex(CODE_FOFF),'LEN',hex(code_len))
print('RX_FILESZ',hex(rx_new_filesz),'RX_END',hex(0x13000+rx_new_filesz))
print('RW_MEMSZ',hex(rw_new_memsz),'TABLES_END',hex(TABLES_END))
print('TABLE_DEV',hex(0x5bd000),'TABLE_SRV',hex(0x5bd200))
print('PATCH_SITES',len(PATCHES))
for va,sym in sorted(PATCHES.items(), key=lambda kv:kv[0]): print(hex(va),sym,hex(syms[sym]))
