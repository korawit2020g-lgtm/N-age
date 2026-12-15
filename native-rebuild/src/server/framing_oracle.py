"""Read original native bytes and emulate only the pure packet-extraction method."""
from pathlib import Path
import argparse,hashlib,json,random,struct,sys
import pefile
from unicorn import Uc,UC_ARCH_X86,UC_MODE_32
from unicorn.x86_const import UC_X86_REG_EAX,UC_X86_REG_EBX,UC_X86_REG_ECX,UC_X86_REG_EDX,UC_X86_REG_ESI,UC_X86_REG_EDI,UC_X86_REG_EBP,UC_X86_REG_ESP

ROOT=Path(__file__).resolve().parents[3]
LAB_ROOT=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--source',type=Path,default=ROOT/'deliverables/Nage9-Ready/Server/GameServer/regdll/INetwork.dll',help='Verified INetwork.dll path; never executed')
parser.add_argument('--output',type=Path,default=LAB_ROOT/'tests/server-framing-oracle.json')
args=parser.parse_args()
SOURCE=args.source.resolve()
b=SOURCE.read_bytes()
assert hashlib.sha256(b).hexdigest()=='25505e1ef7712060c0165ce11a3c0486b14ab922d6e4981046fe8ae1af41649d'
pe=pefile.PE(data=b);code=pe.get_data(0x1495,152)
assert code[:6].hex()=='558bec83ec0c' and code[-3:].hex()=='c21400'
ENTRY=0x60001495;STOP=0x60001f00;OBJ=0x200000;BUF=0x201000;OUT=0x202000;SUM=0x203000;CNT=SUM+4;SP=0x30f000
pack=lambda *x:struct.pack('<'+'I'*len(x),*x)
def native(data,capacity,already_buffered=0):
    assert 0<=already_buffered<=len(data)
    u=Uc(UC_ARCH_X86,UC_MODE_32)
    u.mem_map(0x60001000,0x1000);u.mem_write(ENTRY,code)
    u.mem_map(0x200000,0x5000);u.mem_map(0x300000,0x10000)
    if data:u.mem_write(BUF,data)
    u.mem_write(OBJ,pack(BUF,0xffffffff,BUF+already_buffered,BUF,4096-already_buffered,already_buffered,4096,0))
    u.mem_write(SP,pack(STOP,len(data)-already_buffered,OUT,capacity,SUM,CNT))
    stable={UC_X86_REG_EBX:0x12345678,UC_X86_REG_ESI:0x23456789,UC_X86_REG_EDI:0x3456789a,UC_X86_REG_EBP:0x308000}
    for reg,value in stable.items():u.reg_write(reg,value)
    u.reg_write(UC_X86_REG_ESP,SP);u.reg_write(UC_X86_REG_ECX,OBJ)
    u.emu_start(ENTRY,STOP,count=10000)
    assert u.reg_read(UC_X86_REG_ESP)==SP+24
    assert all(u.reg_read(reg)==value for reg,value in stable.items())
    total,count=struct.unpack('<II',bytes(u.mem_read(SUM,8)))
    buffered=struct.unpack('<I',bytes(u.mem_read(OBJ+0x14,4)))[0]
    consumed=len(data)-buffered
    frames=[]
    for i in range(count):
        size,pointer=struct.unpack('<II',bytes(u.mem_read(OUT+i*8,8)))
        frames.append(dict(payload_size=size,payload_offset=pointer-BUF,payload_hex=bytes(u.mem_read(pointer,size)).hex()))
    assert bytes(u.mem_read(BUF,len(data)))==data if data else True
    return dict(consumed_bytes=consumed,payload_bytes=total,packet_count=count,frames=frames,remaining_hex=data[consumed:].hex())

def model(data,capacity):
    consumed=0;total=0;frames=[]
    while len(frames)<capacity and len(data)-consumed>2:
        size=data[consumed]|(data[consumed+1]<<8)
        if len(data)-consumed-2<size:break
        frames.append(dict(payload_size=size,payload_offset=consumed+2,payload_hex=data[consumed+2:consumed+2+size].hex()))
        total+=size;consumed+=size+2
    return dict(consumed_bytes=consumed,payload_bytes=total,packet_count=len(frames),frames=frames,remaining_hex=data[consumed:].hex())

named=[('empty','',4,0),('single_header_byte','03',4,0),('header_without_payload','0300',4,0),
       ('incomplete_payload','05004142',4,0),('one_packet','0300414243',4,0),
       ('two_packets_unaligned_second_header','030041424302004445',4,0),
       ('capacity_limit','030041424302004445',1,0),('no_output_capacity','0300414243',0,0),
       ('zero_payload_header_only','0000',4,0),('zero_payload_with_following_byte','000058',4,0),
       ('maximum_prefix_incomplete','ffff58',4,0),('partial_receive_accounting','0300414243',4,2)]
cases=[]
for name,text,cap,prior in named:
    data=bytes.fromhex(text);expected=native(data,cap,prior);assert expected==model(data,cap)
    cases.append(dict(name=name,input_hex=text,packet_capacity=cap,already_buffered=prior,expected=expected))
rng=random.Random(91495)
for i in range(64):
    data=b''.join(struct.pack('<H',n)+bytes(rng.randrange(256) for _ in range(n)) for n in [rng.randrange(0,25) for _ in range(rng.randrange(1,8))])
    data=data[:rng.randrange(len(data)+1)];cap=rng.randrange(0,7);prior=rng.randrange(len(data)+1)
    expected=native(data,cap,prior);assert expected==model(data,cap)
    cases.append(dict(name='deterministic_stream_'+str(i),input_hex=data.hex(),packet_capacity=cap,already_buffered=prior,expected=expected))
report=dict(status='PASS',source_sha256=hashlib.sha256(b).hexdigest(),source_function_va=hex(ENTRY),source_body_bytes=152,source_body_sha256=hashlib.sha256(code).hexdigest(),
            original_abi='x86 ECX=this; 5 stack arguments; RET0x14; output uint32 length/pointer pairs',
            api_abi='New standalone C Lab API; natural host pointer layout; not binary-compatible replacement for INetwork COM',
            original_instruction_emulation_cases=len(cases),native_calls_or_game_execution=False,cases=cases,
            unverified='Compiled C must still be run against these vectors by the Lab build/test harness; original invalid pointer/input behavior was not emulated.')
out=args.output.resolve()
out.parent.mkdir(parents=True,exist_ok=True)
out.write_text(json.dumps(report,indent=2),encoding='utf-8')
print(json.dumps({k:report[k] for k in ('status','source_function_va','source_body_sha256','original_instruction_emulation_cases','native_calls_or_game_execution')},indent=2))
