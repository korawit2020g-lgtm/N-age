#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nage9_server_framing.h"
#include "nage9_server_drop.h"
#include "server_framing_oracle.h"
#include "server_drop_oracle.h"

_Static_assert(sizeof(void *) == 4, "Oracle DLL tests validate the Win32 target");
_Static_assert(sizeof(Nage9PacketView) == 8, "Win32 borrowed packet view ABI");
_Static_assert(sizeof(Nage9FrameExtractResult) == 12, "Framing result ABI");
_Static_assert(sizeof(Nage9DropEntry) == 8, "Lab drop entry is host layout, not packed6");
_Static_assert(sizeof(Nage9DropWeight) == 8, "Lab input weight host layout");
_Static_assert(sizeof(Nage9DropPickResult) == 20, "Drop result ABI");

typedef struct ServerOracleCounts {
    unsigned *checks;
    unsigned *failures;
} ServerOracleCounts;

static void server_oracle_check(ServerOracleCounts *counts, int passed,
                                const char *case_name, const char *operation)
{
    ++*counts->checks;
    if (!passed) {
        ++*counts->failures;
        printf("SERVER_ORACLE FAIL [%s]: %s\n", case_name, operation);
    }
}

static int hex_nibble(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static uint8_t *decode_hex(const char *hex, size_t *length)
{
    const size_t chars = strlen(hex);
    size_t index;
    uint8_t *bytes;
    if ((chars & 1u) != 0) return NULL;
    *length = chars / 2;
    bytes = (uint8_t *)malloc(*length + 1);
    if (bytes == NULL) return NULL;
    for (index = 0; index < *length; ++index) {
        const int high = hex_nibble(hex[index * 2]);
        const int low = hex_nibble(hex[index * 2 + 1]);
        if (high < 0 || low < 0) {
            free(bytes);
            return NULL;
        }
        bytes[index] = (uint8_t)((high << 4) | low);
    }
    return bytes;
}

static void test_framing_oracles(ServerOracleCounts *counts)
{
    size_t vector_index;
    for (vector_index = 0; vector_index < NAGE9LAB_SERVER_FRAMING_ORACLE_COUNT; ++vector_index) {
        const Nage9Lab_ServerFramingOracle *oracle = &nage9lab_server_framing_oracles[vector_index];
        size_t input_length = 0;
        uint8_t *decoded = decode_hex(oracle->input_hex, &input_length);
        uint8_t *storage = NULL;
        uint8_t *snapshot = NULL;
        Nage9PacketView *view_storage = NULL;
        Nage9PacketView *view_snapshot = NULL;
        Nage9PacketView *views;
        Nage9FrameExtractResult result;
        const size_t view_bytes = ((size_t)oracle->capacity + 2) * sizeof(Nage9PacketView);
        uint32_t frame_index;
        int32_t status;

        server_oracle_check(counts, decoded != NULL, oracle->name, "decode recorded input");
        if (decoded == NULL) continue;
        storage = (uint8_t *)malloc(input_length + 2);
        snapshot = (uint8_t *)malloc(input_length + 2);
        view_storage = (Nage9PacketView *)malloc(view_bytes);
        view_snapshot = (Nage9PacketView *)malloc(view_bytes);
        server_oracle_check(counts, storage != NULL && snapshot != NULL &&
                            view_storage != NULL && view_snapshot != NULL,
                            oracle->name, "allocate guarded fixture buffers");
        if (storage == NULL || snapshot == NULL || view_storage == NULL || view_snapshot == NULL) {
            free(decoded);free(storage);free(snapshot);free(view_storage);free(view_snapshot);
            continue;
        }
        memset(storage, 0xA7, input_length + 2);
        memcpy(storage + 1, decoded, input_length);
        memcpy(snapshot, storage, input_length + 2);
        memset(view_storage, 0xB6, view_bytes);
        memcpy(view_snapshot, view_storage, view_bytes);
        memset(&result, 0xC5, sizeof(result));
        views = view_storage + 1;

        /* The Lab API takes the whole already-accounted span. Original receive
         * partitioning recorded as already_buffered is not an extra API input. */
        status = nage9_server_extract_packets(storage + 1, (uint32_t)input_length,
                                               views, oracle->capacity, &result);
        server_oracle_check(counts, status == NAGE9_FRAME_OK, oracle->name, "DLL status");
        server_oracle_check(counts, result.consumed_bytes == oracle->consumed &&
                            result.payload_bytes == oracle->payload_bytes &&
                            result.packet_count == oracle->count,
                            oracle->name, "result counts vs original opcode oracle");
        server_oracle_check(counts, memcmp(storage, snapshot, input_length + 2) == 0,
                            oracle->name, "input and adjacent guards unchanged");
        server_oracle_check(counts, memcmp(view_storage, view_snapshot, sizeof(Nage9PacketView)) == 0,
                            oracle->name, "prefix packet-view guard unchanged");
        if (oracle->count <= oracle->capacity) {
            const size_t untouched_bytes = ((size_t)oracle->capacity - oracle->count + 1) * sizeof(Nage9PacketView);
            server_oracle_check(counts, memcmp(views + oracle->count,
                                view_snapshot + 1 + oracle->count, untouched_bytes) == 0,
                                oracle->name, "unused views and suffix guard unchanged");
        }
        for (frame_index = 0; frame_index < oracle->count; ++frame_index) {
            const Nage9Lab_ServerFrameOracle *frame = &oracle->frames[frame_index];
            size_t payload_length = 0;
            uint8_t *payload = decode_hex(frame->payload_hex, &payload_length);
            const int valid_span = (size_t)frame->payload_offset <= input_length &&
                (size_t)frame->payload_size <= input_length - (size_t)frame->payload_offset;
            server_oracle_check(counts, payload != NULL && payload_length == frame->payload_size && valid_span,
                                oracle->name, "recorded payload span is valid");
            if (payload != NULL && valid_span) {
                const uint8_t *expected_pointer = storage + 1 + frame->payload_offset;
                server_oracle_check(counts, views[frame_index].payload_size == frame->payload_size &&
                                    views[frame_index].payload == expected_pointer,
                                    oracle->name, "exact payload size and borrowed input pointer");
                if (views[frame_index].payload == expected_pointer && payload_length == frame->payload_size) {
                    server_oracle_check(counts, memcmp(views[frame_index].payload, payload, payload_length) == 0,
                                        oracle->name, "payload bytes vs original oracle");
                }
            }
            free(payload);
        }
        {
            size_t remaining_length = 0;
            uint8_t *remaining = decode_hex(oracle->remaining_hex, &remaining_length);
            const int valid_remaining = (size_t)oracle->consumed <= input_length &&
                remaining_length == input_length - (size_t)oracle->consumed;
            server_oracle_check(counts, remaining != NULL && valid_remaining,
                                oracle->name, "recorded remaining-byte count");
            if (remaining != NULL && valid_remaining) {
                server_oracle_check(counts, memcmp(storage + 1 + oracle->consumed,
                                    remaining, remaining_length) == 0,
                                    oracle->name, "remaining suffix retained exactly");
            }
            free(remaining);
        }
        free(decoded);free(storage);free(snapshot);free(view_storage);free(view_snapshot);
    }
}

static void test_drop_oracles(ServerOracleCounts *counts)
{
    size_t vector_index;
    for (vector_index = 0; vector_index < NAGE9LAB_SERVER_RNG_ORACLE_COUNT; ++vector_index) {
        const Nage9Lab_ServerRngOracle *oracle = &nage9lab_server_rng_oracles[vector_index];
        uint32_t state = oracle->seed;
        const uint32_t raw = nage9_server_drop_rng_next(&state);
        server_oracle_check(counts, raw == oracle->raw_draw && state == oracle->seed_after,
                            oracle->name, "DLL RNG return and twice-advanced state vs original opcodes");
    }
    server_oracle_check(counts, nage9_server_drop_rng_next(NULL) == UINT32_C(0),
                        "rng-null-state", "NULL RNG state is rejected with 0");
    for (vector_index = 0; vector_index < NAGE9LAB_SERVER_PICK_ORACLE_COUNT; ++vector_index) {
        const Nage9Lab_ServerPickOracle *oracle = &nage9lab_server_pick_oracles[vector_index];
        Nage9DropEntry entries[50], snapshot[50];
        struct {uint32_t before;Nage9DropPickResult value;uint32_t after;} result;
        uint32_t state = oracle->seed;
        uint32_t entry_index;
        int32_t status;
        memset(entries, 0xA7, sizeof(entries));
        for (entry_index = 0; entry_index < oracle->count; ++entry_index) entries[entry_index] = oracle->entries[entry_index];
        memcpy(snapshot, entries, sizeof(entries));
        memset(&result, 0xB6, sizeof(result));
        result.before = UINT32_C(0x11223344);result.after = UINT32_C(0x55667788);
        status = nage9_server_drop_pick(oracle->count == 0 ? NULL : entries,
                                        oracle->count, &state, &result.value);
        server_oracle_check(counts, status == NAGE9_DROP_OK, oracle->name, "DLL drop picker status");
        server_oracle_check(counts, state == oracle->seed_after &&
                            result.value.raw_draw == oracle->raw_draw && result.value.roll == oracle->roll &&
                            result.value.matched == oracle->matched && result.value.entry_index == oracle->entry_index &&
                            result.value.item_id == oracle->item_id,
                            oracle->name, "selection fields and RNG state vs original opcode oracle");
        server_oracle_check(counts, memcmp(entries, snapshot, sizeof(entries)) == 0,
                            oracle->name, "picker leaves table and unused entries unchanged");
        server_oracle_check(counts, result.before == UINT32_C(0x11223344) && result.after == UINT32_C(0x55667788),
                            oracle->name, "drop-result guards unchanged");
    }
    for (vector_index = 0; vector_index < NAGE9LAB_SERVER_X2_ORACLE_COUNT; ++vector_index) {
        const Nage9Lab_ServerX2Oracle *oracle = &nage9lab_server_x2_oracles[vector_index];
        Nage9DropEntry entries[52], snapshot[52];
        const size_t weight_bytes = (size_t)oracle->count * sizeof(Nage9DropWeight);
        Nage9DropWeight *weights = (Nage9DropWeight *)malloc(weight_bytes + 1);
        Nage9DropWeight *weight_snapshot = (Nage9DropWeight *)malloc(weight_bytes + 1);
        uint32_t total = UINT32_C(0xDEADBEEF), entry_index, previous = 0;
        int32_t status;
        server_oracle_check(counts, weights != NULL && weight_snapshot != NULL,
                            oracle->name, "allocate x2 policy input copies");
        if (weights == NULL || weight_snapshot == NULL) {free(weights);free(weight_snapshot);continue;}
        if (weight_bytes != 0) memcpy(weights, oracle->weights, weight_bytes);
        if (weight_bytes != 0) memcpy(weight_snapshot, weights, weight_bytes);
        memset(entries, 0xC5, sizeof(entries));memcpy(snapshot, entries, sizeof(entries));
        status = nage9_server_drop_prepare_x2(oracle->count == 0 ? NULL : weights,
                                               oracle->count, entries + 1, &total);
        server_oracle_check(counts, status == oracle->status && total == oracle->total,
                            oracle->name, "NEW x2 policy status and total");
        server_oracle_check(counts, memcmp(weights, weight_snapshot, weight_bytes) == 0,
                            oracle->name, "x2 input weights unchanged");
        if (status != NAGE9_DROP_OK) {
            server_oracle_check(counts, memcmp(entries, snapshot, sizeof(entries)) == 0,
                                oracle->name, "rejected x2 proposal leaves entire output unchanged");
        } else {
            for (entry_index = 0; entry_index < oracle->count; ++entry_index) {
                const Nage9DropEntry *actual = &entries[entry_index + 1];
                const Nage9DropEntry *expected = &oracle->entries[entry_index];
                server_oracle_check(counts, actual->item_id == expected->item_id &&
                                    actual->cumulative_weight == expected->cumulative_weight,
                                    oracle->name, "NEW x2 per-entry ID/order/cumulative threshold");
                if (weights[entry_index].item_id >= 45000 && weights[entry_index].item_id <= 45499) {
                    server_oracle_check(counts, actual->cumulative_weight - previous == weights[entry_index].weight,
                                        oracle->name, "class90 currency selection weight preserved (not a money-amount test)");
                }
                previous = actual->cumulative_weight;
            }
            server_oracle_check(counts, memcmp(entries, snapshot, sizeof(Nage9DropEntry)) == 0 &&
                                memcmp(entries + 1 + oracle->count, snapshot + 1 + oracle->count,
                                  (size_t)(51 - oracle->count) * sizeof(Nage9DropEntry)) == 0,
                                oracle->name, "x2 prefix guard, unused rows and suffix guard unchanged");
        }
        free(weights);free(weight_snapshot);
    }
}

static void test_drop_validation(ServerOracleCounts *counts)
{
    Nage9DropEntry bad[2] = {{1,8},{2,7}};
    Nage9DropPickResult result;
    uint32_t state = UINT32_C(0x12345678), total;
    int32_t status;
    Nage9DropEntry output[50], snapshot[50];
    const Nage9DropWeight boundary_weights[4] = {{44999,7},{45000,11},{45499,13},{45500,17}};
    status = nage9_server_drop_pick(bad,2,&state,&result);
    server_oracle_check(counts, status == NAGE9_DROP_INVALID_ARGUMENT && state == UINT32_C(0x12345678) &&
                        result.raw_draw == 0 && result.roll == 0 && result.matched == 0 &&
                        result.entry_index == UINT32_MAX && result.item_id == 0,
                        "invalid_descending_thresholds", "reject before RNG advancement and reset result");
    bad[0].cumulative_weight = NAGE9_DROP_DENOMINATOR + 1;
    server_oracle_check(counts, nage9_server_drop_pick(bad,1,&state,&result) == NAGE9_DROP_INVALID_ARGUMENT &&
                        state == UINT32_C(0x12345678), "invalid_threshold_over_denominator", "reject before RNG");
    server_oracle_check(counts, nage9_server_drop_pick(bad,51,&state,&result) == NAGE9_DROP_INVALID_ARGUMENT &&
                        state == UINT32_C(0x12345678), "invalid_pick_count51", "reject count before table reads/RNG");
    server_oracle_check(counts, nage9_server_drop_pick(NULL,1,&state,&result) == NAGE9_DROP_INVALID_ARGUMENT &&
                        state == UINT32_C(0x12345678), "null_pick_entries", "pointer guard before RNG");
    server_oracle_check(counts, nage9_server_drop_pick(NULL,0,NULL,&result) == NAGE9_DROP_INVALID_ARGUMENT,
                        "null_pick_rng", "new Lab API guard");
    server_oracle_check(counts, nage9_server_drop_pick(NULL,0,&state,NULL) == NAGE9_DROP_INVALID_ARGUMENT &&
                        state == UINT32_C(0x12345678), "null_pick_result", "new Lab API guard before RNG");
    memset(output, 0xA7, sizeof(output));memcpy(snapshot, output, sizeof(output));
    total = UINT32_C(0xDEADBEEF);
    server_oracle_check(counts, nage9_server_drop_prepare_x2(NULL,1,output,&total) == NAGE9_DROP_INVALID_ARGUMENT &&
                        total == 0 && memcmp(output,snapshot,sizeof(output)) == 0,
                        "null_x2_weights", "reject without output mutation");
    server_oracle_check(counts, nage9_server_drop_prepare_x2(boundary_weights,4,output,NULL) == NAGE9_DROP_INVALID_ARGUMENT &&
                        memcmp(output,snapshot,sizeof(output)) == 0,
                        "null_x2_total", "reject without output mutation");
    server_oracle_check(counts, nage9_server_drop_prepare_x2(boundary_weights,4,output,&total) == NAGE9_DROP_OK &&
                        total == 72 && output[0].cumulative_weight == 14 && output[1].cumulative_weight == 25 &&
                        output[2].cumulative_weight == 38 && output[3].cumulative_weight == 72,
                        "class90_id_boundaries", "NEW policy doubles44999/45500; preserves45000..45499");
}

void Nage9Lab_RunServerOracleTests(unsigned *checks, unsigned *failures)
{
    ServerOracleCounts counts;
    if (checks == NULL || failures == NULL) {
        printf("SERVER_ORACLE FAIL: caller supplied null test counters\n");
        return;
    }
    counts.checks = checks;counts.failures = failures;
    test_framing_oracles(&counts);
    test_drop_oracles(&counts);
    test_drop_validation(&counts);
}
