#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "nage9_client_logic.h"
#include "nage9_server_framing.h"
#include "client_geometry_oracle.h"

_Static_assert(sizeof(void *) == 4, "This test validates the x86 build only");
_Static_assert(sizeof(Nage9Lab_Rect32) == 16, "RECT32 size");
_Static_assert(sizeof(Nage9PacketView) == 8, "x86 packet view size");

static unsigned checks;
static unsigned failures;
void Nage9Lab_RunServerOracleTests(unsigned *check_count, unsigned *failure_count);

static void check(int passed, const char *name)
{
    ++checks;
    if (!passed) {
        ++failures;
        printf("FAIL: %s\n", name);
    }
}

static void put_i32(uint8_t *target, size_t offset, int32_t value)
{
    memcpy(target + offset, &value, sizeof(value));
}

static uint8_t call_original_client_abi(void *sprite, const void *mouse, int *balanced)
{
    void (__cdecl *entry)(void) = Nage9Lab_ClientSpritePointInRectOriginalAbi;
    uint8_t hit;
    uint32_t before, after;
    __asm {
        mov before, esp
        mov ecx, sprite
        push mouse
        call entry
        mov hit, al
        mov after, esp
        mov esp, before
    }
    *balanced = before == after;
    return hit;
}

static void test_client(void)
{
    size_t index;
    for (index = 0; index < NAGE9LAB_CLIENT_POINT_ORACLE_COUNT; ++index) {
        const int32_t *p = nage9lab_client_point_oracles[index].input;
        uint8_t sprite[0x100], mouse[0x110], expected[0x100], hit = 0xEE;
        uint8_t value;
        int balanced = 0;
        memset(sprite, 0xA7, sizeof(sprite));
        memset(mouse, 0xB6, sizeof(mouse));
        put_i32(sprite, NAGE9LAB_SPRITE_ORIGIN_X_OFFSET, p[0]);
        put_i32(sprite, NAGE9LAB_SPRITE_ORIGIN_Y_OFFSET, p[1]);
        put_i32(sprite, NAGE9LAB_SPRITE_HIT_WIDTH_OFFSET, p[2]);
        put_i32(sprite, NAGE9LAB_SPRITE_HIT_HEIGHT_OFFSET, p[3]);
        put_i32(mouse, NAGE9LAB_MOUSE_X_OFFSET, p[4]);
        put_i32(mouse, NAGE9LAB_MOUSE_Y_OFFSET, p[5]);
        memcpy(expected, sprite, sizeof(sprite));
        expected[NAGE9LAB_SPRITE_HOVER_OFFSET] = nage9lab_client_point_oracles[index].hit;
        value = Nage9Lab_ClientPointInRect(p[0],p[1],p[2],p[3],p[4],p[5]);
        check(value == nage9lab_client_point_oracles[index].hit, "point value vs native opcode oracle");
        check(Nage9Lab_ClientSpritePointInRect(sprite,sizeof(sprite),mouse,sizeof(mouse),&hit) == 0,
              "checked sprite adapter status");
        check(hit == value && memcmp(sprite,expected,sizeof(sprite)) == 0,
              "checked sprite result and hover-only mutation");
        sprite[NAGE9LAB_SPRITE_HOVER_OFFSET] = 0xA7;
        value = call_original_client_abi(sprite,mouse,&balanced);
        check(balanced && value == hit && memcmp(sprite,expected,sizeof(sprite)) == 0,
              "ECX input AL result and RET4 ABI bridge");
        hit = 0xEE;
        memcpy(sprite,expected,sizeof(sprite));
        check(Nage9Lab_ClientSpritePointInRect(sprite,NAGE9LAB_SPRITE_MIN_BYTES-1,mouse,sizeof(mouse),&hit) == -2 &&
              hit == 0xEE && memcmp(sprite,expected,sizeof(sprite)) == 0,
              "short sprite rejected without writes");
        check(Nage9Lab_ClientSpritePointInRect(sprite,sizeof(sprite),mouse,NAGE9LAB_MOUSE_MIN_BYTES-1,&hit) == -2 && hit == 0xEE,
              "short mouse rejected");
    }
    for (index = 0; index < NAGE9LAB_CLIENT_LOGIN_ORACLE_COUNT; ++index) {
        const int32_t *p = nage9lab_client_login_oracles[index].input;
        Nage9Lab_Rect32 rect;
        check(Nage9Lab_ClientLoginSetRectWithOffsets(&rect,p[0],p[1],p[2],p[3],
              nage9lab_client_login_oracles[index].offset_x,nage9lab_client_login_oracles[index].offset_y) == 1 &&
              memcmp(&rect,nage9lab_client_login_oracles[index].rect,sizeof(rect)) == 0,
              "Login rectangle vs native helper oracle");
    }
    for (index = 0; index < NAGE9LAB_CLIENT_CHARACTER_ORACLE_COUNT; ++index) {
        const int32_t *p = nage9lab_client_character_oracles[index].input;
        Nage9Lab_Rect32 rect;
        check(Nage9Lab_ClientCharacterSetRect(&rect,p[0],p[1],p[2],p[3]) == 1 &&
              memcmp(&rect,nage9lab_client_character_oracles[index].rect,sizeof(rect)) == 0,
              "Character rectangle vs native helper oracle");
    }
    check(Nage9Lab_ClientLoginSetRectWithOffsets(NULL,0,0,0,0,0,0) == 0, "null Login output guard");
    check(Nage9Lab_ClientCharacterSetRect(NULL,0,0,0,0) == 0, "null Character output guard");
    check(Nage9Lab_ClientSpritePointInRect(NULL,0,NULL,0,NULL) == -1, "null sprite guard");
}

static void test_server(void)
{
    const uint8_t packets[] = {1,0,0xAA,2,0,0xBB,0xCC,0,0};
    const uint8_t zero[] = {0,0,0x42};
    const uint8_t incomplete[] = {5,0,0xAA,0xBB};
    Nage9PacketView views[4];
    Nage9FrameExtractResult result;
    uint8_t *large;
    int32_t status;
    check(nage9_server_extract_packets(NULL,0,NULL,0,&result) == 0 && result.packet_count == 0,
          "empty frame span");
    status = nage9_server_extract_packets(packets,(uint32_t)sizeof(packets),views,4,&result);
    check(status == 0 && result.packet_count == 2 && result.payload_bytes == 3 && result.consumed_bytes == 7,
          "complete packets plus strict two-byte trailing header");
    check(views[0].payload_size == 1 && views[0].payload == packets+2 && views[1].payload_size == 2 && views[1].payload == packets+5,
          "packet sizes and borrowed payload pointers");
    check(nage9_server_extract_packets(packets,(uint32_t)sizeof(packets),views,1,&result) == 0 && result.packet_count == 1 && result.consumed_bytes == 3,
          "capacity limits extraction without consuming next packet");
    check(nage9_server_extract_packets(zero,2,views,4,&result) == 0 && result.packet_count == 0 && result.consumed_bytes == 0,
          "original strict remaining greater than two behavior");
    check(nage9_server_extract_packets(zero,3,views,4,&result) == 0 && result.packet_count == 1 && result.consumed_bytes == 2 && views[0].payload_size == 0,
          "zero payload with extra buffered byte");
    check(nage9_server_extract_packets(incomplete,4,views,4,&result) == 0 && result.packet_count == 0 && result.consumed_bytes == 0,
          "partial packet retained");
    check(nage9_server_extract_packets(packets,9,views,0,&result) == 0 && result.consumed_bytes == 0,
          "zero output capacity does not consume");
    check(nage9_server_extract_packets(NULL,1,views,4,&result) == -1 && result.consumed_bytes == 0 && result.packet_count == 0,
          "invalid input pointer guard");
    check(nage9_server_extract_packets(packets,9,NULL,1,&result) == -1,
          "invalid output pointer guard");
    check(nage9_server_extract_packets(packets,9,views,4,NULL) == -1, "null result guard");
    large = (uint8_t *)malloc(65538);
    check(large != NULL, "large packet allocation");
    if (large != NULL) {
        memset(large,0xA9,65538);
        large[0] = 0xFF;
        large[1] = 0xFF;
        check(nage9_server_extract_packets(large,65537,views,4,&result) == 0 && result.packet_count == 1 &&
              result.consumed_bytes == 65537 && result.payload_bytes == 65535 && views[0].payload == large+2 &&
              large[65537] == 0xA9, "uint16 maximum payload and no input writes");
        check(nage9_server_extract_packets(large,65536,views,4,&result) == 0 && result.packet_count == 0,
              "one byte short of maximum payload");
        free(large);
    }
}

int main(void)
{
    test_client();
    test_server();
    Nage9Lab_RunServerOracleTests(&checks,&failures);
    printf("%s: %u checks; %u failures\n", failures ? "FAIL" : "PASS",checks,failures);
    return failures ? 1 : 0;
}
