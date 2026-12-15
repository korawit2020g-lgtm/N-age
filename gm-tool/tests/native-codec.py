from pathlib import Path
import json,hashlib,struct,sys,base64,importlib.util
import pefile,capstone
from unicorn import Uc,UC_ARCH_X86,UC_MODE_32,UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_ESP,UC_X86_REG_EBP,UC_X86_REG_ECX,UC_X86_REG_EAX,UC_X86_REG_EIP
ROOT=Path(__file__).resolve().parents[2]
OUT=ROOT/'deliverables/Nage9-GMTool/reports';OUT.mkdir(exist_ok=True)
checks=[]
def check(v,name):
 if not v:raise AssertionError(name)
 checks.append(name)
def make(path):
 pe=pefile.PE(str(path));u=Uc(UC_ARCH_X86,UC_MODE_32);base=pe.OPTIONAL_HEADER.ImageBase
 u.mem_map(base,(pe.OPTIONAL_HEADER.SizeOfImage+4095)&~4095);u.mem_write(base,pe.get_memory_mapped_image())
 u.mem_map(0x2000000,0x20000);u.mem_map(0x3000000,0x20000);u.mem_map(0xa000000,0x1000)
 return pe,u
def call(u,addr,obj,args,stubs=()):
 sentinel=0xa000000;esp=0x2010000;u.reg_write(UC_X86_REG_ESP,esp);u.reg_write(UC_X86_REG_EBP,0)
 u.reg_write(UC_X86_REG_ECX,obj);u.mem_write(esp,struct.pack('<'+'I'*(len(args)+1),sentinel,*args))
 def hook(uc,address,size,user):
  if address in stubs:
   sp=uc.reg_read(UC_X86_REG_ESP);ret=struct.unpack('<I',uc.mem_read(sp,4))[0]
   if address==0x4d2bc0:
    dst,src,n=struct.unpack('<III',uc.mem_read(sp+4,12));uc.mem_write(dst,bytes(uc.mem_read(src,n)));uc.reg_write(UC_X86_REG_EAX,dst)
   uc.reg_write(UC_X86_REG_ESP,sp+4);uc.reg_write(UC_X86_REG_EIP,ret)
 h=u.hook_add(UC_HOOK_CODE,hook)
 try:u.emu_start(addr,sentinel,count=1000000)
 finally:u.hook_del(h)
 return u.reg_read(UC_X86_REG_EAX)&0xff
system=ROOT/'deliverables/Nage9-Ready/Server/GameServer/system_server/system_server.exe'
mapfile=ROOT/'deliverables/Nage9-Ready/Server/GameServer/map/map1/[1]map_borbon.exe'
fixture=json.loads((ROOT/'.staging/gm-native-codec-fixture.json').read_text())
item=base64.b64decode(fixture['item']);check(len(item)==60,'fixture is actual 60-byte item emitted by GMTool backend')
pe,u=make(system);src=0x3000000;obj=0x3010000;u.mem_write(src,item)
for fn,offset,limit,label in [(0x45fc50,0x375,18,'bag'),(0x45fce0,0x7ad,12,'warehouse')]:
 for slot in [0,limit-1]:
  u.mem_write(obj,bytes(0x2000));result=call(u,fn,obj,[src,slot],(0x4d2bc0,0x4d2b80))
  check(result==1 and bytes(u.mem_read(obj+offset+slot*60,60))==item,f'native system packet copies full GMTool item into {label} slot {slot}')
 u.mem_write(obj,bytes(0x2000));result=call(u,fn,obj,[src,limit],(0x4d2bc0,0x4d2b80))
 check(result==0 and bytes(u.mem_read(obj,0x2000))==bytes(0x2000),f'native system rejects out-of-range {label} slot without writing')
mp,v=make(mapfile);definition=0x3000000;inventory=0x3010000
meta=bytearray(200);struct.pack_into('<H',meta,0,21001);meta[0x2f]=1;struct.pack_into('<H',meta,0x30,7770)
v.mem_write(definition,bytes(meta));v.mem_write(inventory,bytes(0x1600));result=call(v,0x4199c0,inventory,[definition,int(fixture['serial']),0,1])
check(result==1 and bytes(v.mem_read(inventory+0x9b4,60))==item,'native map attach creates byte-for-byte identical plain weapon to GMTool codec')
meta=bytearray(200);struct.pack_into('<H',meta,0,11001);meta[0x2f]=50
v.mem_write(definition,bytes(meta));v.mem_write(inventory,bytes(0x1600));result=call(v,0x4199c0,inventory,[definition,330030001,0,50])
expected=bytearray(60);struct.pack_into('<HI',expected,0,11001,330030001);struct.pack_into('<HH',expected,56,50,50)
check(result==1 and bytes(v.mem_read(inventory+0x9b4,60))==bytes(expected),'native map stack initialization confirms ID/unaligned serial/count/max offsets')
v.mem_write(inventory,bytes(0x1600));result=call(v,0x4199c0,inventory,[definition,330030002,0,51])
check(result==0,'native map independently rejects quantity above catalog maxcount')
skill=0x3010000;v.mem_write(skill,bytes(0x400));v.mem_write(skill+0x88,b'\x05'+bytes(27)+b'\x14')
for id,expected_value in [(0,0),(1,5),(29,20)]:
 check(call(v,0x4d0110,skill,[id])==expected_value,f'native special skill getter confirms one-based ID {id} mapping')
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
evidence=[]
for path,pe,ranges in [(system,pe,[(0x421600,0xc4),(0x421939,0x11d),(0x45efdb,0x63),(0x45fc50,0x66),(0x45fce0,0x66)]),(mapfile,mp,[(0x40aa80,0x3e),(0x4199c0,0x1e0),(0x4d0110,0x56),(0x4d0180,0x172),(0x4d0030,0xae)])]:
 evidence.append({'file':str(path.relative_to(ROOT)),'sha256':hashlib.sha256(path.read_bytes()).hexdigest(),'functions':{hex(a):[f'{i.address:08x} {i.mnemonic} {i.op_str}' for i in md.disasm(pe.get_data(a-pe.OPTIONAL_HEADER.ImageBase,n),a)] for a,n in ranges}})
result={'status':'PASS','method':'Unicorn x86 execution of original native routines in isolated memory; no server process/network/game login','checks':checks,'total':len(checks),'nativeGameLoginTested':False,'files':evidence,'skillLayoutEvidence':'cskill first eight little-endian DWORDs transmitted at system 0x45EFDB; pskill first 29 bytes at 0x45F00C. Native special IDs subtract 1 (map 0x4D0180). Base class dispatch 0/2/6/7 (map 0x4D0030). Basic names 0..5 from embedded RT_DIALOG 102 control IDs 1027..1032; class 6/7 use EspCesAct/EspPesAct need_skill from SQL. Reserved tails preserved.'}
(OUT/'Native-Codec-QA.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8')
print('Native codec execution: PASS',len(checks),'checks')
