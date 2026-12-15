#include "nage9_client_logic.h"

#if !defined(_MSC_VER) || !defined(_M_IX86)
#error This optional original-ABI bridge requires the MSVC x86 target.
#endif

/* RAW entry matching the observed method contract at00456B50:
 * ECX=sprite, [entryESP+4]=mouse, result=AL, RET4.
 * The portable C function preserves EBX/ESI/EDI/EBP by Win32 cdecl convention.
 * This laboratory bridge has no original VA dependency and patches nothing. */
__declspec(naked) void NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientSpritePointInRectOriginalAbi(void)
{
    __asm {
        mov eax, dword ptr [esp + 4]
        push eax
        push ecx
        call Nage9Lab_ClientSpritePointInRectUnchecked
        add esp, 8
        ret 4
    }
}
