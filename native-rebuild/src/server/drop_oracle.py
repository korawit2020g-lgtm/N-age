"""Emulate the original Map RNG and item picker, never load or execute a game DLL."""
from pathlib import Path
import argparse
import hashlib
import json
import random
import struct
import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32
from unicorn.x86_const import (
    UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX,
    UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP,
)

ROOT = Path(__file__).resolve().parents[3]
LAB_ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--source', type=Path, default=ROOT/'deliverables/Nage9-Ready/Server/GameServer/map/map1/[1]map_borbon.exe', help='Verified original Map EXE path; never executed')
parser.add_argument('--crt', type=Path, help='Matching MSVCRTD.DLL path; default beside the Map EXE')
parser.add_argument('--output', type=Path, default=LAB_ROOT/'tests/server-drop-oracle.json')
args = parser.parse_args()
SOURCE = args.source.resolve()
CRT = args.crt.resolve() if args.crt else SOURCE.with_name('MSVCRTD.DLL')
binary = SOURCE.read_bytes()
assert hashlib.sha256(binary).hexdigest() == 'e9722a2f8a9db5c16e7112247474b0eba81300a008affd28d4c16c7ba5e979fa'
pe = pefile.PE(data=binary)
crt_binary = CRT.read_bytes()
crt_pe = pefile.PE(data=crt_binary)
PICK, PICK_SIZE, RNG, RNG_SIZE = 0x42a990, 326, 0x42f740, 112
THUNK, CRT_THUNK, IAT = 0x4037dd, 0x4dfafe, 0x82e610
CHKESP = 0x102315e0
pick_code = pe.get_data(PICK-0x400000, PICK_SIZE)
rng_code = pe.get_data(RNG-0x400000, RNG_SIZE)
assert pick_code[-3:] == bytes.fromhex('c20c00')
assert rng_code[-1:] == b'\xc3'
assert crt_pe.get_data(CHKESP-crt_pe.OPTIONAL_HEADER.ImageBase, 3) == bytes.fromhex('7501c3')
pack = lambda *x: struct.pack('<'+'I'*len(x), *x)
OBJ, GROUPS, OUT, ACTOR, SP, STOP = 0x200000, 0x201000, 0x202000, 0x210000, 0x30f000, 0x4f0000
DENOM = 10000000

def machine():
    u = Uc(UC_ARCH_X86, UC_MODE_32)
    u.mem_map(0x400000, 0x100000)
    u.mem_map(0x82e000, 0x1000)
    u.mem_map(0x10231000, 0x1000)
    u.mem_map(0x200000, 0x20000)
    u.mem_map(0x300000, 0x10000)
    u.mem_write(PICK, pick_code)
    u.mem_write(RNG, rng_code)
    u.mem_write(THUNK, pe.get_data(THUNK-0x400000, 5))
    u.mem_write(CRT_THUNK, pe.get_data(CRT_THUNK-0x400000, 6))
    u.mem_write(IAT, pack(CHKESP))
    # Only the actual CRT success path (JNE error; RET). Invalid stack paths
    # intentionally cannot continue into the unloaded diagnostic code.
    u.mem_write(CHKESP, crt_pe.get_data(CHKESP-crt_pe.OPTIONAL_HEADER.ImageBase, 3))
    for reg, value in ((UC_X86_REG_EBX,0x12345678), (UC_X86_REG_ESI,0x23456789),
                       (UC_X86_REG_EDI,0x3456789a), (UC_X86_REG_EBP,0x308000)):
        u.reg_write(reg, value)
    u.reg_write(UC_X86_REG_ESP, SP)
    return u

def native_rng(seed):
    u = machine()
    u.mem_write(OBJ, pack(seed))
    u.mem_write(SP, pack(STOP))
    u.reg_write(UC_X86_REG_ECX, OBJ)
    u.emu_start(RNG, STOP, count=1000)
    assert u.reg_read(UC_X86_REG_ESP) == SP+4
    return dict(raw_draw=u.reg_read(UC_X86_REG_EAX),
                seed_after=struct.unpack('<I', bytes(u.mem_read(OBJ,4)))[0])

def native_pick(seed, entries, actor_state=False):
    assert len(entries) <= 50
    u = machine()
    u.mem_write(OBJ, pack(seed, 0, GROUPS))
    u.mem_write(OBJ+4, b'\x01\x01')  # allocated and loaded groups
    group = bytes([len(entries)]) + b''.join(struct.pack('<HI',e['item_id'],e['cumulative_weight']) for e in entries)
    u.mem_write(GROUPS, group + b'\0'*(0x136-len(group)))
    u.mem_write(ACTOR+0x24f0, pack(seed))
    u.mem_write(OUT, b'\xef\xbe')
    u.mem_write(SP, pack(STOP, ACTOR if actor_state else 0, 1, OUT))
    u.reg_write(UC_X86_REG_ECX, OBJ)
    u.emu_start(PICK, STOP, count=20000)
    assert u.reg_read(UC_X86_REG_ESP) == SP+16
    matched = u.reg_read(UC_X86_REG_EAX) & 0xff
    selected = struct.unpack('<H', bytes(u.mem_read(OUT,2)))[0]
    index = bytes(u.mem_read(SP-0x14,1))[0] if matched else 0xffffffff
    state_address = ACTOR+0x24f0 if actor_state else OBJ
    state_after = struct.unpack('<I',bytes(u.mem_read(state_address,4)))[0]
    draw = native_rng(seed)
    assert state_after == draw['seed_after']
    if matched:
        assert selected == entries[index]['item_id']
    else:
        assert selected == 0xbeef  # actual native output is left untouched
    return dict(raw_draw=draw['raw_draw'], roll=draw['raw_draw'] % DENOM,
                seed_after=state_after, matched=matched, entry_index=index,
                item_id=selected if matched else 0)

def model_pick(seed, entries):
    first = (seed*0x10dcd+1) & 0xffffffff
    after = (first*0x10dcd+1) & 0xffffffff
    raw = (seed & 0xffff0000) | (first >> 16)
    roll = raw % DENOM
    for i,e in enumerate(entries):
        if roll < e['cumulative_weight']:
            return dict(raw_draw=raw,roll=roll,seed_after=after,matched=1,entry_index=i,item_id=e['item_id'])
    return dict(raw_draw=raw,roll=roll,seed_after=after,matched=0,entry_index=0xffffffff,item_id=0)

randomizer = random.Random(0x42a990)
seeds = [0,1,0xffff,0x10000,0x7fffffff,0x80000000,0xfffffffe,0xffffffff]
seeds += [randomizer.getrandbits(32) for _ in range(12)]
rng_cases = [dict(name='native_rng_'+str(i),seed=s,expected=native_rng(s)) for i,s in enumerate(seeds)]
pick_cases = []
def add_pick(name, seed, thresholds, actor=False):
    entries = [dict(item_id=100+i,cumulative_weight=w) for i,w in enumerate(thresholds)]
    expected = native_pick(seed,entries,actor)
    assert expected == model_pick(seed,entries)
    pick_cases.append(dict(name=name,seed=seed,native_rng_source='actor+0x24f0' if actor else 'this',entries=entries,expected=expected))

for seed in (0,1,0xffffffff):
    roll = native_rng(seed)['raw_draw'] % DENOM
    add_pick('empty_group_'+str(seed),seed,[])
    add_pick('zero_weights_'+str(seed),seed,[0,0,0],True)
    add_pick('full_denominator_'+str(seed),seed,[DENOM])
    add_pick('threshold_equal_roll_'+str(seed),seed,[roll],True)
    add_pick('threshold_roll_plus_one_'+str(seed),seed,[roll+1])
    add_pick('first_match_strict_boundary_'+str(seed),seed,[roll,roll,roll+1,DENOM],True)
add_pick('fifty_entries',0x12345678,[i*200000 for i in range(1,51)])
add_pick('zero_followed_by_full',0x80000000,[0,DENOM],True)
for i in range(48):
    seed=randomizer.getrandbits(32)
    count=randomizer.randrange(0,51)
    thresholds=sorted(randomizer.randrange(DENOM+1) for _ in range(count))
    add_pick('random_group_'+str(i),seed,thresholds,bool(i&1))

policy_inputs = [
    ('empty',[]),
    ('single_item',[(123,1000000)]),
    ('money_45001',[(45001,9000000)]),
    ('class90_bounds',[(44999,1),(45000,1),(45499,1),(45500,1)]),
    ('mixed_money_item',[(45001,1000000),(123,2000000),(124,0)]),
    ('exact_limit',[(123,5000000)]),
    ('one_over_limit',[(123,5000001)]),
    ('overflow_uint32_input',[(123,0xffffffff)]),
    ('money_over_limit',[(45001,10000001)]),
    ('combined_over_limit',[(45001,1000000),(123,4500001)]),
    ('fifty_entries',[(i+1,100000) for i in range(50)]),
    ('fifty_one_entries',[(i+1,1) for i in range(51)]),
]
x2_policy_cases=[]
for name,weights in policy_inputs:
    total=0;entries=[];status=0
    if len(weights)>50:status=-1
    else:
        for item,w in weights:
            total+=w*(1 if item//500==90 else 2)
            entries.append(dict(item_id=item,cumulative_weight=total))
        if total>DENOM:status=-2
    x2_policy_cases.append(dict(name=name,weights=[dict(item_id=i,weight=w) for i,w in weights],
        expected=dict(status=status,total_weight=total if status==0 else 0,entries=entries if status==0 else [])))

report=dict(status='PASS',source_sha256=hashlib.sha256(binary).hexdigest(),
    original_rng=dict(va=hex(RNG),body_bytes=RNG_SIZE,body_sha256=hashlib.sha256(rng_code).hexdigest()),
    original_picker=dict(va=hex(PICK),body_bytes=PICK_SIZE,body_sha256=hashlib.sha256(pick_code).hexdigest()),
    debug_stack_check=dict(module_sha256=hashlib.sha256(crt_binary).hexdigest(),va=hex(CHKESP),success_path_bytes='7501c3'),
    native_calls_or_game_execution=False,denominator=DENOM,
    provenance='RNG/pick expected outputs captured from original x86 instructions in Unicorn with synthetic state. Microsoft CRT valid stack path emulated. No game process, native DLL load, network or SQL operation.',
    limits='New API validation, entry_index/item_id zeroing and x2 preparation are Lab contracts. Native no-match leaves caller item word untouched. x2 policy fixtures are new-policy expected values, not native oracle results. Original RNG source offsets/group addressing are outside new API.',
    rng_cases=rng_cases,pick_cases=pick_cases,x2_policy_cases=x2_policy_cases)
out=args.output.resolve()
out.parent.mkdir(parents=True,exist_ok=True)
out.write_text(json.dumps(report,indent=2),encoding='utf-8')
print(json.dumps(dict(status=report['status'],rng_cases=len(rng_cases),pick_cases=len(pick_cases),
    x2_policy_cases=len(x2_policy_cases),original_rng=report['original_rng'],original_picker=report['original_picker']),indent=2))
