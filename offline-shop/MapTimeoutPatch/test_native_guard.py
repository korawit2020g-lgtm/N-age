"""Execute actual original/patched x86 timeout function in Unicorn; no game process/network."""
from pathlib import Path
import json
import struct
import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
from unicorn.x86_const import *
from build_patch import ROOT, SOURCE_ROOT, ORIGINAL_SHA, HOOK, CAVE, make_patch, sha

ENTRY = 0x459450
SENTINEL = 0x30000300
PLAYER = 0x20000000
STACK = 0x10008000
NETWORK = 0x30000000
VTABLE = 0x30000080
SEND = 0x30000200
REGS = [UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX,
        UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP]
VALUES = [0x11111111, 0x22222222, 0x33333333, 0x44444444,
          0x55555555, 0x66666666, 0x77777777]

def execute(blob, state, delta, player_id=100000, active=1, transfer=0,
            pointer=PLAYER, stop_at_resume=False, neighboring_state_bytes=0):
    pe = pefile.PE(data=blob)
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    uc.mem_map(0x400000, 0x500000)
    uc.mem_write(0x400000, pe.get_memory_mapped_image())
    uc.mem_map(0x10000000, 0x10000)
    uc.mem_map(PLAYER, 0x10000)
    uc.mem_map(NETWORK, 0x1000)
    uc.mem_write(NETWORK, struct.pack('<I', VTABLE))
    uc.mem_write(VTABLE+0x38, struct.pack('<I', SEND))
    uc.mem_write(0x575190, struct.pack('<I', NETWORK))
    if pointer == PLAYER:
        uc.mem_write(PLAYER+0x1A0, bytes([state]))
        uc.mem_write(PLAYER+0x1A1, neighboring_state_bytes.to_bytes(3, 'little'))
        uc.mem_write(PLAYER+0x182, bytes([active]))
        uc.mem_write(PLAYER+0x180, bytes([transfer]))
        uc.mem_write(PLAYER+0x24E4, struct.pack('<I', 100000))
        uc.mem_write(PLAYER+0x40, struct.pack('<I', 123))
    uc.mem_write(STACK, struct.pack('<III', SENTINEL, pointer, (100000+delta)&0xFFFFFFFF))
    for r, v in zip(REGS, VALUES): uc.reg_write(r, v)
    uc.reg_write(UC_X86_REG_ESP, STACK)
    uc.reg_write(UC_X86_REG_EFLAGS, 0x202)
    result = dict(sendCount=0, reachedGuard=False, reachedOriginalTimeout=False)

    def ret(value=None, pop=0):
        sp = uc.reg_read(UC_X86_REG_ESP)
        target = struct.unpack('<I', uc.mem_read(sp, 4))[0]
        if value is not None: uc.reg_write(UC_X86_REG_EAX, value)
        uc.reg_write(UC_X86_REG_ESP, sp+4+pop)
        uc.reg_write(UC_X86_REG_EIP, target)

    def hook(uc, address, size, _):
        if address == SENTINEL:
            result['finalEsp'] = uc.reg_read(UC_X86_REG_ESP)
            result['finalRegs'] = [uc.reg_read(r) for r in REGS]
            uc.emu_stop(); return
        if address == CAVE: result['reachedGuard'] = True
        if address == 0x4594B5:
            result['reachedOriginalTimeout'] = True
            if stop_at_resume:
                result['resumeRegs'] = [uc.reg_read(r) for r in REGS]
                result['resumeEsp'] = uc.reg_read(UC_X86_REG_ESP)
                # Only arithmetic flags can be live through MOV/JMP; next SUB replaces them.
                result['resumeStack'] = bytes(uc.mem_read(uc.reg_read(UC_X86_REG_ESP), 0x70)).hex()
                uc.emu_stop(); return
        if address == 0x4013DE: ret(player_id)
        elif address in (0x403D19, 0x4029F5, 0x403CDD): ret(0)
        elif address == 0x4DFAFE: ret()
        elif address == 0x401FF5:
            sp = uc.reg_read(UC_X86_REG_ESP)
            pid = struct.unpack('<I', uc.mem_read(sp+4, 4))[0]
            dst = uc.reg_read(UC_X86_REG_ECX)
            uc.mem_write(dst, struct.pack('<HI', 0xBE0, pid))
            ret(dst, 4)
        elif address == 0x402CFC: ret(123)
        elif address == SEND:
            sp = uc.reg_read(UC_X86_REG_ESP)
            args = struct.unpack('<IIIII', uc.mem_read(sp+4, 20))
            assert args[0] == NETWORK and args[1] == 123 and args[3:] == (6, 0)
            assert bytes(uc.mem_read(args[2], 6)) == struct.pack('<HI', 0xBE0, player_id)
            result['sendCount'] += 1
            ret(1, 20)
    uc.hook_add(UC_HOOK_CODE, hook)
    uc.emu_start(ENTRY, SENTINEL+1, count=1000)
    if not stop_at_resume:
        assert result['finalEsp'] == STACK+12, result
        # MSVC callee-saved registers must survive both native and patched function.
        for i in [1,4,5,6]: assert result['finalRegs'][i] == VALUES[i], result
    return result

def main():
    source = next((SOURCE_ROOT/'map/map1').glob('*.exe')).read_bytes()
    assert sha(source) == ORIGINAL_SHA
    patched, chunks = make_patch(source)
    assert patched == (ROOT/'candidate/map_server-state10.exe').read_bytes()
    cases = []
    for state in [0,1,9,10,11,12]:
        for delta in [0,29999,30000,30001,60000]:
            before = execute(source, state, delta)
            after = execute(patched, state, delta)
            expected = int(delta >= 30000)
            assert before['sendCount'] == expected
            assert after['sendCount'] == (0 if state == 10 else expected)
            assert after['reachedOriginalTimeout'] == (state != 10)
            if state != 10:
                # Full native behavior: return register values and stack identical.
                assert before == dict(after, reachedGuard=False), (state,delta,before,after)
                pre = execute(source,state,delta,stop_at_resume=True)
                post = execute(patched,state,delta,stop_at_resume=True)
                for k in ['resumeRegs','resumeEsp','resumeStack']: assert pre[k] == post[k], k
            cases.append(dict(state=state, elapsedMs=delta, originalKicks=before['sendCount'],
                              patchedKicks=after['sendCount']))
    # Invalid/nonplayer pointer must not be dereferenced by the new guard: original ID gate returns first.
    for pid in [0,99999]:
        a=execute(source,10,60000,player_id=pid,pointer=0xDEAD0000)
        b=execute(patched,10,60000,player_id=pid,pointer=0xDEAD0000)
        assert a == b and not b['reachedGuard']
    for active,transfer in [(0,0),(1,1)]:
        a=execute(source,10,60000,active=active,transfer=transfer)
        b=execute(patched,10,60000,active=active,transfer=transfer)
        assert a == b and not b['reachedGuard']
    # Native ShopCreate reads/writes BYTE +1A0; neighboring fields must not affect its value.
    for state in [9,10]:
        a=execute(source,state,60000,neighboring_state_bytes=0x123456)
        b=execute(patched,state,60000,neighboring_state_bytes=0x123456)
        assert b['sendCount'] == (0 if state == 10 else a['sendCount'])
    report=dict(status='PASS', tests=36, nativeFunction='00459450', hook='004594AF',
                abi='Original prologue and eligibility gates unchanged; callee RET8; preserved EBX/ESI/EDI/EBP',
                shopStateWidth='BYTE at Player+1A0; native0042E726 C681A00100000A writes10',
                originalSha256=sha(source), patchedSha256=sha(patched), cases=cases,
                limitation='Static/Unicorn proof only; actual two-account sale after detach still required')
    (ROOT/'test-results.json').write_text(json.dumps(report,indent=2),encoding='utf8')
    print(json.dumps({k:v for k,v in report.items() if k!='cases'}))

if __name__ == '__main__': main()
