#ifndef NAGE9LAB_CLIENT_LOGIC_H
#define NAGE9LAB_CLIENT_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(NAGE9LAB_CLIENT_EXPORTS)
#define NAGE9LAB_CLIENT_API __declspec(dllexport)
#elif defined(_WIN32) && defined(NAGE9LAB_CLIENT_IMPORTS)
#define NAGE9LAB_CLIENT_API __declspec(dllimport)
#else
#define NAGE9LAB_CLIENT_API
#endif

#if defined(_MSC_VER)
#define NAGE9LAB_CLIENT_CALL __cdecl
#elif defined(__i386__) && defined(__GNUC__)
#define NAGE9LAB_CLIENT_CALL __attribute__((cdecl))
#else
#define NAGE9LAB_CLIENT_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* These are observed offsets, not a guessed definition of either game class. */
enum {
    NAGE9LAB_SPRITE_ORIGIN_X_OFFSET = 0xC0,
    NAGE9LAB_SPRITE_ORIGIN_Y_OFFSET = 0xC4,
    NAGE9LAB_SPRITE_HIT_WIDTH_OFFSET = 0xD8,
    NAGE9LAB_SPRITE_HIT_HEIGHT_OFFSET = 0xDC,
    NAGE9LAB_SPRITE_HOVER_OFFSET = 0xF9,
    NAGE9LAB_SPRITE_MIN_BYTES = 0xFA,
    NAGE9LAB_MOUSE_X_OFFSET = 0x104,
    NAGE9LAB_MOUSE_Y_OFFSET = 0x108,
    NAGE9LAB_MOUSE_MIN_BYTES = 0x10C,
    NAGE9LAB_CLIENT_OK = 0,
    NAGE9LAB_CLIENT_NULL_ARGUMENT = -1,
    NAGE9LAB_CLIENT_SHORT_BUFFER = -2
};

/* A new value type with the known Win32 RECT field order; not a game class. */
typedef struct Nage9Lab_Rect32 {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} Nage9Lab_Rect32;

/* Pure value logic recovered from Client VA00456B50. Signed comparisons include
 * all four edges. Extent additions wrap exactly as 32-bit x86 ADD instructions.
 * Negative extents are not normalized. No floating-point arithmetic is used. */
NAGE9LAB_CLIENT_API uint8_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientPointInRect(int32_t origin_x, int32_t origin_y,
                         int32_t hit_width, int32_t hit_height,
                         int32_t mouse_x, int32_t mouse_y);

/* A C-callable byte-buffer adapter, not the original method calling convention.
 * Buffers must provide the minimum byte counts above and remain stable ordinary
 * memory for the call. Reads are unaligned-safe little-endian 32-bit reads.
 * Hover byte F9 is cleared before testing and set to one only for a hit.
 * All other sprite bytes are unchanged. Pointers are intentionally unchecked. */
NAGE9LAB_CLIENT_API uint8_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientSpritePointInRectUnchecked(void *sprite, const void *mouse);

/* New checked API: 0 succeeds and stores 0/1 to hit. -1 denotes a null pointer,
 * -2 a short buffer. Validation errors do not write sprite or hit. hit must not
 * alias either input buffer. This validation is not part of the original game. */
NAGE9LAB_CLIENT_API int32_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientSpritePointInRect(void *sprite, size_t sprite_bytes,
                               const void *mouse, size_t mouse_bytes,
                               uint8_t *hit);

/* Pure reconstruction of helper006C5940, with its two signed 16-bit globals
 * supplied explicitly rather than reading original absolute addresses.
 * right/bottom are copied unchanged, exactly as arguments to Win32 SetRect.
 * Returns1 for a valid output,0 for NULL (the NULL check is a new API guard). */
NAGE9LAB_CLIENT_API int32_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientLoginSetRectWithOffsets(Nage9Lab_Rect32 *rect,
                                     int32_t left, int32_t top,
                                     int32_t right, int32_t bottom,
                                     int16_t offset_x, int16_t offset_y);

/* Pure reconstruction of helper006C5980: left+=240; top+=(top<500?60:120).
 * Branch uses signed original top. All additions wrap32. right/bottom unchanged.
 * Returns1 for a valid output,0 for NULL (the NULL check is a new API guard). */
NAGE9LAB_CLIENT_API int32_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientCharacterSetRect(Nage9Lab_Rect32 *rect,
                              int32_t left, int32_t top,
                              int32_t right, int32_t bottom);

#if defined(_MSC_VER) && defined(_M_IX86)
/* RAW MACHINE ENTRY, provided only by nage9_client_original_abi_x86.c.
 * Do not call using this C declaration: it intentionally specifies no C input
 * contract. To exercise original ABI, put sprite in ECX, push mouse, CALL, and
 * read AL. The entry preserves Win32 callee-saved registers and executes RET4.
 * It is not a drop-in game patch and does not locate any live game object. */
NAGE9LAB_CLIENT_API void NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientSpritePointInRectOriginalAbi(void);
#endif

#ifdef __cplusplus
}
#endif

#endif
