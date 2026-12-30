// Test harness: maps the patched map server at its own address and runs its real buff code.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>
typedef unsigned char u8;
static int fails=0; static void ck(bool ok,const char*w){printf("%s %s\n",ok?"PASS":"FAIL",w);if(!ok)fails++;}
struct Pk{char kind;DWORD id;int n;u8 b[64];};static std::vector<Pk> sent;
static void __fastcall RecArea(void*,void*,DWORD id,void*p,DWORD n,DWORD){Pk k{'A',id,(int)n};memcpy(k.b,p,n<64?n:64);sent.push_back(k);}
static DWORD __fastcall RecOne(void*,void*,DWORD id,void*p,DWORD n){Pk k{'O',id,(int)n};memcpy(k.b,p,n<64?n:64);sent.push_back(k);return 1;}
static void jmp(DWORD va,void*to){DWORD o;VirtualProtect((void*)va,5,PAGE_EXECUTE_READWRITE,&o);*(u8*)va=0xE9;*(int*)(va+1)=(int)to-(int)va-5;}
static bool load(const char*path){
  FILE*f=fopen(path,"rb");if(!f)return false;fseek(f,0,2);long n=ftell(f);rewind(f);std::vector<u8> d(n);fread(d.data(),1,n,f);fclose(f);
  auto dos=(IMAGE_DOS_HEADER*)d.data();auto nt=(IMAGE_NT_HEADERS32*)(d.data()+dos->e_lfanew);
  VirtualFree((void*)0x400000,0,MEM_RELEASE);u8*b=(u8*)VirtualAlloc((void*)nt->OptionalHeader.ImageBase,nt->OptionalHeader.SizeOfImage,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE);
  if(!b){printf("no address space\n");return false;}
  memcpy(b,d.data(),nt->OptionalHeader.SizeOfHeaders);auto s=IMAGE_FIRST_SECTION(nt);
  for(int i=0;i<nt->FileHeader.NumberOfSections;i++)memcpy(b+s[i].VirtualAddress,d.data()+s[i].PointerToRawData,s[i].SizeOfRawData);
  auto im=(IMAGE_IMPORT_DESCRIPTOR*)(b+nt->OptionalHeader.DataDirectory[1].VirtualAddress);
  for(;im->Name;im++){const char*nm=(char*)b+im->Name;HMODULE m=LoadLibraryA(nm);if(!m){printf("dll %s %lu\n",nm,GetLastError());return false;}
    DWORD*o=(DWORD*)(b+(im->OriginalFirstThunk?im->OriginalFirstThunk:im->FirstThunk)),*t=(DWORD*)(b+im->FirstThunk);
    for(;*o;o++,t++){FARPROC p=(*o&0x80000000)?GetProcAddress(m,(char*)(*o&0xffff)):GetProcAddress(m,(char*)b+*o+2);if(!p){printf("import %s\n",(char*)b+*o+2);return false;}*t=(DWORD)p;}}
  return true;}
#define W(p,o) (*(WORD*)((u8*)(p)+(o)))
#define D(p,o) (*(DWORD*)((u8*)(p)+(o)))
#define F(p,o) (*(float*)((u8*)(p)+(o)))
#define B(p,o) (*((u8*)(p)+(o)))
struct Ch{u8*c,*st,*pl;};
static Ch mk(DWORD id,WORD right,WORD left,bool mob=false){Ch h;h.c=(u8*)calloc(1,0x3000);h.st=(u8*)calloc(1,0x400);h.pl=(u8*)calloc(1,0x4000);
  D(h.c,0xA0)=id;D(h.c,0x174)=(DWORD)h.st;D(h.c,0xE8)=(DWORD)h.pl;D(h.st,0)=(DWORD)h.c;D(h.st,4)=(DWORD)h.pl;
  W(h.pl,0x10CC+2*0x3C)=right;W(h.pl,0x10CC+3*0x3C)=left;for(int i=0;i<29;i++)B(h.pl,0x130C+2*i)=5;return h;}
static u8*act(int no){return (u8*)0x56E178+0x11C3+(no-1)*0x7E;}
static u8*wact(int no);
typedef void*(__thiscall*Look)(void*,DWORD);typedef void*(__thiscall*Find)(void*,DWORD,DWORD);
static void effect(int no,int kind,float v,float vu,int k,int ku){
  static DWORD bucket[64*3],node[64][3];u8*m=(u8*)0x56E178;static bool init=false; // the server's hash table, one row per bucket
  if(!init){init=true;W(m,0x200A)=64;D(m,0x2010)=(DWORD)bucket;D(m,0x2014)=(DWORD)bucket;for(int i=0;i<64;i++)bucket[3*i+2]=(DWORD)&bucket[3*i];}
  u8*e=(u8*)calloc(1,0x40);node[no][0]=(DWORD)e;node[no][2]=(DWORD)&bucket[3*no];bucket[3*no+2]=(DWORD)node[no];W(e,0)=no;B(e,2)=kind;F(e,3)=100;F(e,0xB)=v;F(e,0xF)=vu;D(e,0x17)=k;D(e,0x1B)=ku;}
static void skill(int type,int no,std::vector<int> ef){u8*a=(u8*)((Find)0x407970)((void*)0x56E178,type,no);B(a,0x76)=10;B(a,0x79)=0;B(a,0xD)=ef.size();for(size_t i=0;i<ef.size();i++){W(a,0xE+3*i)=ef[i];B(a,0x10+3*i)=1;}}
static u8 world[0x46000];
typedef void(__thiscall*Cast)(void*,void*,void*,u8*,void*,DWORD,float,float,DWORD);
static void cast(Ch&a,Ch&t,int type,int no){u8 s[2]={(u8)no,(u8)type};((Cast)0x45CC30)(world,a.c,t.c,s,((Find)0x407970)((void*)0x56E178,type,no),0,0,0,0);}
static int slotMs(Ch&h,int ef){for(int i=0;i<10;i++)if(B(h.st,0x25C+21*i+5)==ef)return D(h.st,0x25C+21*i+0xD);return -1;}
static void tick(Ch&h){DWORD t=*(int*)0x437D28+0x437D2C;((void(__thiscall*)(void*,void*,DWORD))t)(world,h.c,GetTickCount());}
static void run(Ch&h,int ms){DWORD e=GetTickCount()+ms;while((int)(e-GetTickCount())>0){tick(h);Sleep(15);}}
static int loadTest(const char*exe){ // real Windows loader, stopped before the first server instruction
  STARTUPINFOA si={sizeof si};PROCESS_INFORMATION pi;char dir[MAX_PATH];strcpy(dir,exe);*strrchr(dir,'\\')=0;
  if(!CreateProcessA(exe,0,0,0,0,DEBUG_ONLY_THIS_PROCESS|CREATE_NO_WINDOW,0,dir,&si,&pi)){printf("start %lu\n",GetLastError());return 1;}
  DEBUG_EVENT ev;int bp=0;bool ok=false;DWORD limit=GetTickCount()+20000;
  while(GetTickCount()<limit&&WaitForDebugEvent(&ev,5000)){DWORD c=DBG_CONTINUE;
    if(ev.dwDebugEventCode==CREATE_PROCESS_DEBUG_EVENT&&ev.u.CreateProcessInfo.hFile)CloseHandle(ev.u.CreateProcessInfo.hFile);
    if(ev.dwDebugEventCode==LOAD_DLL_DEBUG_EVENT&&ev.u.LoadDll.hFile)CloseHandle(ev.u.LoadDll.hFile);
    if(ev.dwDebugEventCode==EXIT_PROCESS_DEBUG_EVENT)break;
    if(ev.dwDebugEventCode==EXCEPTION_DEBUG_EVENT){DWORD x=ev.u.Exception.ExceptionRecord.ExceptionCode;
      DWORD at=(DWORD)ev.u.Exception.ExceptionRecord.ExceptionAddress;SIZE_T r;
      if(at==0x4DFFD0){u8 a=0,b=0;ReadProcessMemory(pi.hProcess,(void*)0x45DA57,&a,1,&r);ReadProcessMemory(pi.hProcess,(void*)0x437D27,&b,1,&r);
          DWORD t=0;ReadProcessMemory(pi.hProcess,(void*)0x437D28,&t,4,&r);ok=a==0xE9&&b==0xE8&&(t+0x437D2C<0x400000||t+0x437D2C>0x836000);break;}
      else if(x==0x4000001F||x==0x80000003){u8 cc=0xCC;WriteProcessMemory(pi.hProcess,(void*)0x4DFFD0,&cc,1,&r);}
      else c=DBG_EXCEPTION_NOT_HANDLED;}
    ContinueDebugEvent(ev.dwProcessId,ev.dwThreadId,c);}
  TerminateProcess(pi.hProcess,0);printf("%s real Windows load: both hooks in place before the server starts\n",ok?"PASS":"FAIL");return !ok;}
int main(int c,char**v){setvbuf(stdout,0,_IONBF,0);
  if(c>2&&!strcmp(v[1],"load"))return loadTest(v[2]);
  if(!GetEnvironmentVariableA("NB_CHILD",0,0)){ // child gets 0x400000 reserved before anything else runs
    SetEnvironmentVariableA("NB_CHILD","1");STARTUPINFOA si={sizeof si};PROCESS_INFORMATION pi;if(!CreateProcessA(0,GetCommandLineA(),0,0,1,CREATE_SUSPENDED,0,0,&si,&pi))return 9;
    if(!VirtualAllocEx(pi.hProcess,(void*)0x400000,0x500000,MEM_RESERVE,PAGE_NOACCESS))printf("reserve failed %lu\n",GetLastError());
    ResumeThread(pi.hThread);WaitForSingleObject(pi.hProcess,30000);DWORD x=99;GetExitCodeProcess(pi.hProcess,&x);if(x==STILL_ACTIVE)TerminateProcess(pi.hProcess,98);return x;}
  if(!load(v[2])){printf("FAIL load\n");return 2;}
  ck(*(u8*)0x45DA57==0xE9,"duration hook installed by the DLL");
  jmp(0x43B880,RecArea);jmp(0x43BDF0,RecOne);
  if(!strcmp(v[1],"hold")){Sleep(17000);return 0;} // stands for the other 30 map servers
  effect(26,5,5,2.5f,180000,30000);effect(27,7,15,10,180000,30000);effect(30,1,5,4,180000,60000);effect(31,1,25,8,480000,30000);
  effect(28,6,5,3,10000,5000);effect(14,11,3,1.2f,300000,30000);
  skill(7,12,{26,27});skill(7,13,{30});skill(7,14,{31});skill(7,11,{28});skill(6,22,{14});
  if(!strcmp(v[1],"dur")){
    struct{WORD r,l;int sec;const char*n;}t[]={{13439,0,20000,"web gun right"},{0,13439,20000,"web gun left"},{12881,0,10000,"+7"},{13453,0,10000,"EagleGun+7"},{13486,0,10000,"BloodyGun+7"},{0,13490,10000,"125LevelGun+7"},{12882,0,11000,"+8"},{12883,0,12000,"+9"},{12884,0,13000,"+10"},{12885,0,6000,"old +3 slot next to them"},{14201,0,9000,"+6"},{14191,0,8000,"+5"},{14181,0,7000,"+4"},{13541,0,6000,"+3"},{13531,0,5000,"+2"},{13521,0,4000,"+1"},{22521,0,3000,"+0"},{13541,14201,9000,"+3 and +6 -> longer"}};
    for(auto&x:t){Ch a=mk(400001,x.r,x.l),b=mk(400002,0,0);sent.clear();cast(a,a,7,12);cast(a,b,7,13);
      bool ok=slotMs(a,5)==x.sec*1000&&slotMs(a,7)==x.sec*1000&&slotMs(b,1)==x.sec*1000&&!sent.empty();for(auto&p:sent)ok=ok&&*(WORD*)p.b==0x2898&&*(int*)(p.b+17)==x.sec*1000;
      char m[90];sprintf(m,"%s: self and party buff %d s, client told the same",x.n,x.sec);ck(ok,m);}
    Ch a=mk(400001,13439,0),b=mk(400002,0,0);
    cast(a,b,7,11);ck(slotMs(b,6)==10000+5*5000,"enemy debuff keeps its original time");
    cast(a,b,6,22);ck(slotMs(b,11)==300000+5*30000,"wand buff keeps its original time");
    Ch n=mk(400003,0,0);cast(n,n,7,13);ck(slotMs(n,1)==180000+5*60000,"no gun equipped: original time");
    Ch m=mk(0x77359500,13439,0);cast(m,m,7,13);ck(slotMs(m,1)>0&&slotMs(m,1)<1000000,"monster caster: original time");
    float val=F(a.st,0x11C+0);(void)val;Ch s=mk(400004,13439,0);cast(s,s,7,14);for(int i=0;i<10;i++)if(B(s.st,0x25C+21*i+5)==1)ck(F(s.st,0x25C+21*i+9)==25+8*5,"buff strength unchanged");
  }else if(!strcmp(v[1],"mapA")){
    Ch a=mk(400184,13439,0);run(a,3300);cast(a,a,7,12);cast(a,a,7,13);cast(a,a,6,22);run(a,1300);
    ck(slotMs(a,5)>19000000,"map A: buffs run");
    Ch z=mk(400185,13439,0);run(z,3300);cast(z,z,7,13);run(z,1300);
    Ch q=mk(400186,13439,0);run(q,3300);cast(q,q,7,12);tick(q);
    ck(slotMs(q,5)>19000000,"map A: instant-warp player cast 2 buffs (1 tick before leave)");
  }else if(!strcmp(v[1],"mapB")){
    Ch a=mk(400184,13439,0);sent.clear();run(a,1500);ck(slotMs(a,5)==-1,"map B: nothing is sent while the client still loads");
    run(a,2500);int ms=slotMs(a,5);printf("  remaining %d ms\n",ms);
    ck(ms>19900000&&ms<20000000&&slotMs(a,7)>0&&slotMs(a,1)>0&&slotMs(a,11)>0,"map B: all 4 buffs are back with the time left over");
    int pk=0;for(auto&p:sent)if(*(WORD*)p.b==0x2898&&p.kind=='O'&&*(DWORD*)(p.b+6)==400184)pk++;ck(pk==4,"map B: player's client is told about 4 buffs");
    float st=0;for(int o=0x11C;o<0x1A0;o+=4)st+=F(a.st,o);printf("  stat sum %.1f\n",st);ck(st>0,"map B: stat bonus applied");
    int before=sent.size();run(a,2200);int again=0;for(size_t i=before;i<sent.size();i++)if(*(WORD*)sent[i].b==0x2898)again++;ck(again==0,"map B: applied once only");
    float statBefore=0;for(int o=0x11C;o<0x1A0;o+=4)statBefore+=F(a.st,o);
    sent.clear();run(a,1600);
    int rOne=0,rArea=0;for(auto&p:sent)if(*(WORD*)p.b==0x2898&&*(DWORD*)(p.b+6)==400184){if(p.kind=='O')rOne++;else if(p.kind=='A')rArea++;}
    float statAfter=0;for(int o=0x11C;o<0x1A0;o+=4)statAfter+=F(a.st,o);
    printf("  resync one=%d area=%d stat=%.1f->%.1f\n",rOne,rArea,statBefore,statAfter);
    ck(rOne==4&&rArea==0&&statAfter==statBefore,"map B: slow-client resync sends 4 single-target packets without doubling stats");
    for(int i=0;i<10;i++)if(D(a.st,0x25C+21*i+0xD))D(a.st,0x25C+21*i+0xD)=1;run(a,200);st=0;for(int o=0x11C;o<0x1A0;o+=4)st+=F(a.st,o);
    ck(slotMs(a,5)==-1&&st<0.01f&&st>-0.01f,"map B: bonus is removed completely when time ends");run(a,1200);
    Ch a2=mk(400184,13439,0);run(a2,3300);ck(slotMs(a2,5)==-1,"map C: finished buffs do not come back");
    Ch o=mk(400999,13439,0);run(o,3300);ck(slotMs(o,1)==-1,"another player gets nothing");
    Ch q=mk(400186,13439,0);run(q,3300);
    ck(slotMs(q,5)>19000000&&slotMs(q,7)>19000000,"map B: instant-warp player restored buffs saved immediately on cast");
    memset(q.st+0x1AC,0,0x30);memset(q.st+0x25C,0,210);
    Sleep(2700);
    run(q,3300);
    ck(slotMs(q,5)>19000000&&slotMs(q,7)>19000000,"map B: same-map re-entry with reused state pointer restored buffs");
  }
  ck(((Look)0x407A20)((void*)0x56E178,26)!=0,"effect table readable");printf("fails=%d\n",fails);return fails;}
