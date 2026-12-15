#include "nage9_server_framing.h"

/*
 * Reconstructed algorithm from INetwork.dll VA 0x60001495..0x6000152c.
 * Source SHA256: 25505e1ef7712060c0165ce11a3c0486b14ab922d6e4981046fe8ae1af41649d.
 * Original body: 152 bytes, x86 __thiscall, RET 0x14, no callees.
 *
 * Original fields used by the extraction loop:
 *   this+0x0c = pointer to first unconsumed byte;
 *   this+0x14 = buffered byte count;
 *   output entry = {uint32 payload_size, uint32 payload_pointer} on x86.
 * The original separately accounts for newly received bytes in fields
 * +0x08/+0x10/+0x14 before entering this loop. This API instead receives an
 * already-accounted contiguous byte span and returns the consumed count.
 * Names and public ABI below are reconstruction choices, not recovered names.
 */
int32_t NAGE9_SERVER_CALL nage9_server_extract_packets(
    const uint8_t *buffer,
    uint32_t buffered_bytes,
    Nage9PacketView *packets,
    uint32_t packet_capacity,
    Nage9FrameExtractResult *result)
{
    uint32_t consumed = 0;
    uint32_t payload_sum = 0;
    uint32_t count = 0;
    uint32_t remaining = buffered_bytes;

    if (result == 0) {
        return NAGE9_FRAME_INVALID_ARGUMENT;
    }
    result->consumed_bytes = 0;
    result->payload_bytes = 0;
    result->packet_count = 0;

    if ((buffer == 0 && buffered_bytes != 0) ||
        (packets == 0 && packet_capacity != 0)) {
        return NAGE9_FRAME_INVALID_ARGUMENT;
    }

    while (count < packet_capacity && remaining > 2) {
        uint32_t payload_size = (uint32_t)buffer[consumed] |
            ((uint32_t)buffer[consumed + 1] << 8);
        uint32_t packet_size;

        if (remaining - 2 < payload_size) {
            break;
        }

        packet_size = payload_size + 2;
        packets[count].payload_size = payload_size;
        packets[count].payload = buffer + consumed + 2;
        payload_sum += payload_size;
        consumed += packet_size;
        remaining -= packet_size;
        ++count;
    }

    result->consumed_bytes = consumed;
    result->payload_bytes = payload_sum;
    result->packet_count = count;
    return NAGE9_FRAME_OK;
}
