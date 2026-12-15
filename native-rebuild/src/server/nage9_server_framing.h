#ifndef NAGE9_SERVER_FRAMING_H
#define NAGE9_SERVER_FRAMING_H

#include <stdint.h>

/* A new Lab API, NOT the original INetwork.dll COM/binary ABI. */
#if defined(_WIN32)
# if defined(NAGE9_SERVER_BUILD)
#  define NAGE9_SERVER_API __declspec(dllexport)
# elif defined(NAGE9_SERVER_STATIC)
#  define NAGE9_SERVER_API
# else
#  define NAGE9_SERVER_API __declspec(dllimport)
# endif
# define NAGE9_SERVER_CALL __cdecl
#else
# define NAGE9_SERVER_API
# define NAGE9_SERVER_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Nage9PacketView {
    uint32_t payload_size;
    const uint8_t *payload;
} Nage9PacketView;

typedef struct Nage9FrameExtractResult {
    uint32_t consumed_bytes;
    uint32_t payload_bytes;
    uint32_t packet_count;
} Nage9FrameExtractResult;

enum {
    NAGE9_FRAME_OK = 0,
    NAGE9_FRAME_INVALID_ARGUMENT = -1
};

/*
 * Extract complete little-endian uint16-length-prefixed packet views.
 * buffer owns buffered_bytes contiguous readable bytes; packets owns
 * packet_capacity writable entries. Returned views borrow buffer memory.
 *
 * The original function's strict buffered_bytes > 2 condition is preserved:
 * a lone 00 00 zero-length header is not consumed until another byte arrives.
 * No input bytes are changed and no allocation or socket operation occurs.
 * Remaining bytes begin at buffer + result->consumed_bytes.
 *
 * Pointer-validation/status behavior is new to this standalone Lab API.
 * Original receive-state updates are deliberately left to its caller.
 */
NAGE9_SERVER_API int32_t NAGE9_SERVER_CALL nage9_server_extract_packets(
    const uint8_t *buffer,
    uint32_t buffered_bytes,
    Nage9PacketView *packets,
    uint32_t packet_capacity,
    Nage9FrameExtractResult *result);

#ifdef __cplusplus
}
#endif
#endif
