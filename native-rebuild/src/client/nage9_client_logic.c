#include "nage9_client_logic.h"

#include <limits.h>

_Static_assert(CHAR_BIT == 8, "Byte adapters require 8-bit bytes");
_Static_assert(sizeof(int32_t) == 4, "Observed x86 fields are 32-bit");
_Static_assert(sizeof(uint32_t) == 4, "Observed x86 arithmetic is 32-bit");
_Static_assert(sizeof(Nage9Lab_Rect32) == 16, "Win32 RECT has four32-bit fields");
_Static_assert(offsetof(Nage9Lab_Rect32, left) == 0, "RECT.left offset");
_Static_assert(offsetof(Nage9Lab_Rect32, top) == 4, "RECT.top offset");
_Static_assert(offsetof(Nage9Lab_Rect32, right) == 8, "RECT.right offset");
_Static_assert(offsetof(Nage9Lab_Rect32, bottom) == 12, "RECT.bottom offset");
_Static_assert(NAGE9LAB_SPRITE_HOVER_OFFSET + 1 == NAGE9LAB_SPRITE_MIN_BYTES,
               "Sprite byte-view minimum covers hover write");
_Static_assert(NAGE9LAB_SPRITE_HIT_HEIGHT_OFFSET + 4 <= NAGE9LAB_SPRITE_MIN_BYTES,
               "Sprite byte-view minimum covers highest dword read");
_Static_assert(NAGE9LAB_MOUSE_Y_OFFSET + 4 == NAGE9LAB_MOUSE_MIN_BYTES,
               "Mouse byte-view minimum covers highest dword read");

/* Avoid signed-overflow UB and implementation-defined out-of-range casts.
 * This maps an unsigned bit pattern to its signed x86 two's-complement value. */
static int32_t nage9lab_i32_from_bits(uint32_t bits)
{
    if (bits <= (uint32_t)INT32_MAX) {
        return (int32_t)bits;
    }
    return -INT32_C(1) - (int32_t)(UINT32_MAX - bits);
}

static int32_t nage9lab_add_wrap32(int32_t left, int32_t right)
{
    return nage9lab_i32_from_bits((uint32_t)left + (uint32_t)right);
}

static int32_t nage9lab_load_i32le(const unsigned char *bytes, size_t offset)
{
    const unsigned char *p = bytes + offset;
    const uint32_t bits = (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
    return nage9lab_i32_from_bits(bits);
}

uint8_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientPointInRect(int32_t origin_x, int32_t origin_y,
                         int32_t hit_width, int32_t hit_height,
                         int32_t mouse_x, int32_t mouse_y)
{
    /* Same signed branch predicates as JL/JG in00456B76..00456BCA. */
    if (mouse_y < origin_y) {
        return (uint8_t)0;
    }
    if (mouse_y > nage9lab_add_wrap32(origin_y, hit_height)) {
        return (uint8_t)0;
    }
    if (mouse_x > nage9lab_add_wrap32(origin_x, hit_width)) {
        return (uint8_t)0;
    }
    if (mouse_x < origin_x) {
        return (uint8_t)0;
    }
    return (uint8_t)1;
}

uint8_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientSpritePointInRectUnchecked(void *sprite, const void *mouse)
{
    unsigned char *sprite_bytes = (unsigned char *)sprite;
    const unsigned char *mouse_bytes = (const unsigned char *)mouse;

    /* The original method clears F9 before its first mouse-coordinate read. */
    sprite_bytes[NAGE9LAB_SPRITE_HOVER_OFFSET] = 0;
    if (nage9lab_load_i32le(mouse_bytes, NAGE9LAB_MOUSE_Y_OFFSET)
            < nage9lab_load_i32le(sprite_bytes, NAGE9LAB_SPRITE_ORIGIN_Y_OFFSET)) {
        return (uint8_t)0;
    }
    if (nage9lab_load_i32le(mouse_bytes, NAGE9LAB_MOUSE_Y_OFFSET)
            > nage9lab_add_wrap32(
                nage9lab_load_i32le(sprite_bytes, NAGE9LAB_SPRITE_ORIGIN_Y_OFFSET),
                nage9lab_load_i32le(sprite_bytes, NAGE9LAB_SPRITE_HIT_HEIGHT_OFFSET))) {
        return (uint8_t)0;
    }
    if (nage9lab_load_i32le(mouse_bytes, NAGE9LAB_MOUSE_X_OFFSET)
            > nage9lab_add_wrap32(
                nage9lab_load_i32le(sprite_bytes, NAGE9LAB_SPRITE_ORIGIN_X_OFFSET),
                nage9lab_load_i32le(sprite_bytes, NAGE9LAB_SPRITE_HIT_WIDTH_OFFSET))) {
        return (uint8_t)0;
    }
    if (nage9lab_load_i32le(mouse_bytes, NAGE9LAB_MOUSE_X_OFFSET)
            < nage9lab_load_i32le(sprite_bytes, NAGE9LAB_SPRITE_ORIGIN_X_OFFSET)) {
        return (uint8_t)0;
    }
    sprite_bytes[NAGE9LAB_SPRITE_HOVER_OFFSET] = 1;
    return (uint8_t)1;
}

int32_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientSpritePointInRect(void *sprite, size_t sprite_bytes,
                               const void *mouse, size_t mouse_bytes,
                               uint8_t *hit)
{
    if (sprite == NULL || mouse == NULL || hit == NULL) {
        return NAGE9LAB_CLIENT_NULL_ARGUMENT;
    }
    if (sprite_bytes < NAGE9LAB_SPRITE_MIN_BYTES
            || mouse_bytes < NAGE9LAB_MOUSE_MIN_BYTES) {
        return NAGE9LAB_CLIENT_SHORT_BUFFER;
    }
    *hit = Nage9Lab_ClientSpritePointInRectUnchecked(sprite, mouse);
    return NAGE9LAB_CLIENT_OK;
}

int32_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientLoginSetRectWithOffsets(Nage9Lab_Rect32 *rect,
                                     int32_t left, int32_t top,
                                     int32_t right, int32_t bottom,
                                     int16_t offset_x, int16_t offset_y)
{
    if (rect == NULL) {
        return INT32_C(0);
    }
    rect->left = nage9lab_add_wrap32(left, (int32_t)offset_x);
    rect->top = nage9lab_add_wrap32(top, (int32_t)offset_y);
    rect->right = right;
    rect->bottom = bottom;
    return INT32_C(1);
}

int32_t NAGE9LAB_CLIENT_CALL
Nage9Lab_ClientCharacterSetRect(Nage9Lab_Rect32 *rect,
                              int32_t left, int32_t top,
                              int32_t right, int32_t bottom)
{
    if (rect == NULL) {
        return INT32_C(0);
    }
    rect->left = nage9lab_add_wrap32(left, INT32_C(240));
    rect->top = nage9lab_add_wrap32(top, top < INT32_C(500)
        ? INT32_C(60) : INT32_C(120));
    rect->right = right;
    rect->bottom = bottom;
    return INT32_C(1);
}
