"""Execute only three isolated opcode slices on synthetic memory, never the game."""
from pathlib import Path
import hashlib, json, struct, random, argparse
import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import *

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--source',type=Path,required=True,help='Verified source Client EXE; read only')
parser.add_argument('--outdir',type=Path,default=Path(__file__).resolve().parents[1]/'tests')
args=parser.parse_args()
SOURCE=args.source
image = SOURCE.read_bytes()
SHA = hashlib.sha256(image).hexdigest()
assert SHA == '7d376d27349c54c5109ef9803f0a44c1e3c1b55349b49f588a8f6393f10b1630'
pe = pefile.PE(data=image)
STACK, SPRITE, MOUSE, RECT = 0x1008000, 0x2000000, 0x2001000, 0x2002000
SETRECT, STOP = 0x70000000, 0x70000F00
SAVED = {UC_X86_REG_EBX:0x11223344, UC_X86_REG_ESI:0x22334455,
         UC_X86_REG_EDI:0x33445566, UC_X86_REG_EBP:0x44556677}

def create(entry, length):
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    uc.mem_map(entry & ~0xfff, 0x1000)
    uc.mem_map(0x1000000, 0x10000)
    uc.mem_map(SPRITE, 0x4000)
    uc.mem_map(SETRECT, 0x1000)
    off = pe.get_offset_from_rva(entry-pe.OPTIONAL_HEADER.ImageBase)
    uc.mem_write(entry, image[off:off+length])
    uc.mem_write(SETRECT,b'\xc2\x14\x00')
    for reg,value in SAVED.items():uc.reg_write(reg,value)
    uc.reg_write(UC_X86_REG_ESP, STACK)
    def hook(uc,address,size,data):
        if address==STOP:uc.emu_stop()
        elif address==SETRECT:
            ptr,left,top,right,bottom=struct.unpack('<5I',uc.mem_read(uc.reg_read(UC_X86_REG_ESP)+4,20))
            uc.mem_write(ptr,struct.pack('<4I',left,top,right,bottom))
            uc.reg_write(UC_X86_REG_EAX,1)
    uc.hook_add(UC_HOOK_CODE,hook)
    return uc

def point(values):
    uc=create(0x456b50,150)
    before=bytearray(b'\xa5'*0xfa)
    for off,value in zip((0xc0,0xc4,0xd8,0xdc),values[:4]):struct.pack_into('<i',before,off,value)
    uc.mem_write(SPRITE,bytes(before))
    uc.mem_write(MOUSE+0x104,struct.pack('<2i',*values[4:]))
    uc.mem_write(STACK,struct.pack('<2I',STOP,MOUSE))
    uc.reg_write(UC_X86_REG_ECX,SPRITE)
    try:
        uc.emu_start(0x456b50,STOP,count=1000)
    except Exception:
        print('point fault',values,'EIP',hex(uc.reg_read(UC_X86_REG_EIP)),
              'ESP',hex(uc.reg_read(UC_X86_REG_ESP)), 'stack',bytes(uc.mem_read(STACK,8)).hex())
        raise
    result=uc.reg_read(UC_X86_REG_EAX)&255
    after=bytes(uc.mem_read(SPRITE,len(before)))
    assert after[0xf9]==result
    assert all(x==y for i,(x,y) in enumerate(zip(before,after)) if i!=0xf9)
    assert all(uc.reg_read(reg)==value for reg,value in SAVED.items())
    assert uc.reg_read(UC_X86_REG_ESP)==STACK+8
    return {'inputs':dict(zip(('origin_x','origin_y','hit_width','hit_height','mouse_x','mouse_y'),values)),
            'expected_hit':result,'expected_hover':after[0xf9]}

def helper(entry,length,values,offsets=None):
    uc=create(entry,length)
    uc.mem_map(0x6c6000,0x1000)
    uc.mem_write(0x6c6a08,struct.pack('<I',SETRECT))
    if offsets is not None:
        uc.mem_map(0x28dc000,0x1000)
        uc.mem_write(0x28dc2fc,struct.pack('<2h',*offsets))
    uc.mem_write(STACK,struct.pack('<2I',STOP,RECT)+struct.pack('<4i',*values))
    uc.emu_start(entry,STOP,count=1000)
    assert uc.reg_read(UC_X86_REG_EAX)==1
    assert all(uc.reg_read(reg)==value for reg,value in SAVED.items())
    assert uc.reg_read(UC_X86_REG_ESP)==STACK+24
    row={'inputs':dict(zip(('left','top','right','bottom'),values)),
         'expected_rect':list(struct.unpack('<4i',uc.mem_read(RECT,16))),'expected_return':1}
    if offsets is not None:row['offset_x'],row['offset_y']=offsets
    return row

M=2**31-1
m=-2**31
point_cases=[(10,20,4,3,10,20),(10,20,4,3,14,23),(10,20,4,3,12,21),
             (10,20,4,3,9,21),(10,20,4,3,15,21),(10,20,4,3,12,19),(10,20,4,3,12,24),
             (-10,-20,4,3,-10,-20),(0,0,0,0,0,0),(0,0,-1,1,0,0),
             (M-2,0,10,0,M-2,0),(m+2,0,-10,0,0,0),
             (0,m+2,0,-10,0,0),(m,m,M,M,-1,-1)]
login_cases=[((100,200,20,30),(0,0)),((100,200,20,30),(-1,-1)),
             ((100,200,-3,-4),(-32768,32767)),((M,m,7,9),(32767,-32768))]
char_cases=[(10,499,20,30),(10,500,20,30),(10,-1,-3,-4),(M-50,M-50,7,9),(m,m,7,9)]
rng=random.Random(0x9A9E0900)
for _ in range(192):
    x,y=rng.randint(-100000,100000),rng.randint(-100000,100000)
    w,h=rng.randint(0,1024),rng.randint(0,1024)
    mx,my=rng.randint(x-1,x+w+1),rng.randint(y-1,y+h+1)
    point_cases.append((x,y,w,h,mx,my))
for _ in range(64):
    point_cases.append(tuple(rng.randint(m,M) for _ in range(6)))
    login_cases.append((tuple(rng.randint(m,M) for _ in range(4)),
                        (rng.randint(-32768,32767),rng.randint(-32768,32767))))
    char_cases.append((rng.randint(m,M),rng.choice([498,499,500,501,rng.randint(m,M)]),
                       rng.randint(m,M),rng.randint(m,M)))
out={'source_sha256':SHA,'execution_scope':'Isolated known opcode slices and synthetic memory only; Win32 SetRect intercepted as four field copies',
     'helper_return_status_model':'SetRect stub returns1 for supplied valid synthetic RECT; geometry comes from helper opcodes, not an execution of installed Win32 SetRect',
     'deterministic_random_seed':'0x9A9E0900',
     'point_vectors':[point(v) for v in point_cases],
     'login_vectors':[helper(0x6c5940,28,v,o) for v,o in login_cases],
     'character_vectors':[helper(0x6c5980,36,v) for v in char_cases],
     'oracle_checks':'Original point and helpers preserve EBX/ESI/EDI/EBP; point RET4 and helpers stdcallRET20 observed; no sprite writes exceptF9'}
destination=args.outdir/'client-geometry-oracle.json'
destination.parent.mkdir(parents=True,exist_ok=True)
destination.write_text(json.dumps(out,indent=2)+'\n',encoding='utf-8')
def literal(value):
    if value==m:return '(-INT32_C(2147483647)-INT32_C(1))'
    return f'INT32_C({value})'
def values(items):return '{'+','.join(literal(v) for v in items)+'}'
header=['/* Generated from isolated original x86 opcode slices; do not hand-edit. */',
        '#ifndef NAGE9LAB_CLIENT_GEOMETRY_ORACLE_H','#define NAGE9LAB_CLIENT_GEOMETRY_ORACLE_H',
        '#include <stdint.h>','#include <stddef.h>',
        'typedef struct {int32_t input[6];uint8_t hit;} Nage9Lab_ClientPointOracleVector;',
        'static const Nage9Lab_ClientPointOracleVector nage9lab_client_point_oracles[] = {']
for row in out['point_vectors']:header.append('    {'+values(row['inputs'].values())+','+str(row['expected_hit'])+'},')
header+=['};','#define NAGE9LAB_CLIENT_POINT_ORACLE_COUNT (sizeof(nage9lab_client_point_oracles)/sizeof(nage9lab_client_point_oracles[0]))',
         'typedef struct {int32_t input[4];int16_t offset_x;int16_t offset_y;int32_t rect[4];} Nage9Lab_ClientLoginOracleVector;',
         'static const Nage9Lab_ClientLoginOracleVector nage9lab_client_login_oracles[] = {']
for row in out['login_vectors']:header.append('    {'+values(row['inputs'].values())+','+str(row['offset_x'])+','+str(row['offset_y'])+','+values(row['expected_rect'])+'},')
header+=['};','#define NAGE9LAB_CLIENT_LOGIN_ORACLE_COUNT (sizeof(nage9lab_client_login_oracles)/sizeof(nage9lab_client_login_oracles[0]))',
         'typedef struct {int32_t input[4];int32_t rect[4];} Nage9Lab_ClientCharacterOracleVector;',
         'static const Nage9Lab_ClientCharacterOracleVector nage9lab_client_character_oracles[] = {']
for row in out['character_vectors']:header.append('    {'+values(row['inputs'].values())+','+values(row['expected_rect'])+'},')
header+=['};','#define NAGE9LAB_CLIENT_CHARACTER_ORACLE_COUNT (sizeof(nage9lab_client_character_oracles)/sizeof(nage9lab_client_character_oracles[0]))','#endif']
destination.with_name('client_geometry_oracle.h').write_text('\n'.join(header)+'\n',encoding='utf-8')
print(f'Wrote {len(point_cases)} point, {len(login_cases)} login, {len(char_cases)} character opcode-oracle vectors to {destination}')
