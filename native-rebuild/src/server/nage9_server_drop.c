#include "nage9_server_drop.h"

uint32_t NAGE9_SERVER_CALL nage9_server_drop_rng_next(uint32_t *state)
{
    uint32_t old_state;
    uint32_t first_state;

    if (state == 0) {
        return UINT32_C(0);
    }
    old_state = *state;
    first_state = old_state * UINT32_C(0x10dcd) + UINT32_C(1);
    *state = first_state * UINT32_C(0x10dcd) + UINT32_C(1);
    return (old_state & UINT32_C(0xffff0000)) | (first_state >> 16);
}

int32_t NAGE9_SERVER_CALL nage9_server_drop_pick(
    const Nage9DropEntry *entries,
    uint32_t entry_count,
    uint32_t *rng_state,
    Nage9DropPickResult *result)
{
    uint32_t i;
    uint32_t previous = UINT32_C(0);

    if (result == 0) {
        return NAGE9_DROP_INVALID_ARGUMENT;
    }
    result->raw_draw = UINT32_C(0);
    result->roll = UINT32_C(0);
    result->matched = UINT32_C(0);
    result->entry_index = UINT32_MAX;
    result->item_id = UINT32_C(0);
    if (rng_state == 0 || entry_count > NAGE9_DROP_MAX_ENTRIES ||
        (entry_count != UINT32_C(0) && entries == 0)) {
        return NAGE9_DROP_INVALID_ARGUMENT;
    }
    for (i = UINT32_C(0); i < entry_count; ++i) {
        const uint32_t current = entries[i].cumulative_weight;
        if (current < previous || current > NAGE9_DROP_DENOMINATOR) {
            return NAGE9_DROP_INVALID_ARGUMENT;
        }
        previous = current;
    }

    result->raw_draw = nage9_server_drop_rng_next(rng_state);
    result->roll = result->raw_draw % NAGE9_DROP_DENOMINATOR;
    for (i = UINT32_C(0); i < entry_count; ++i) {
        if (result->roll < entries[i].cumulative_weight) {
            result->matched = UINT32_C(1);
            result->entry_index = i;
            result->item_id = (uint32_t)entries[i].item_id;
            break;
        }
    }
    return NAGE9_DROP_OK;
}

int32_t NAGE9_SERVER_CALL nage9_server_drop_prepare_x2(
    const Nage9DropWeight *weights,
    uint32_t entry_count,
    Nage9DropEntry *entries,
    uint32_t *total_weight)
{
    uint32_t i;
    uint32_t total = UINT32_C(0);

    if (total_weight == 0) {
        return NAGE9_DROP_INVALID_ARGUMENT;
    }
    *total_weight = UINT32_C(0);
    if (entry_count > NAGE9_DROP_MAX_ENTRIES ||
        (entry_count != UINT32_C(0) && (weights == 0 || entries == 0))) {
        return NAGE9_DROP_INVALID_ARGUMENT;
    }
    for (i = UINT32_C(0); i < entry_count; ++i) {
        const uint32_t factor =
            ((uint32_t)weights[i].item_id / UINT32_C(500) == UINT32_C(90)) ?
            UINT32_C(1) : UINT32_C(2);
        if (weights[i].weight > (NAGE9_DROP_DENOMINATOR - total) / factor) {
            return NAGE9_DROP_WEIGHT_OVERFLOW;
        }
        total += weights[i].weight * factor;
    }

    total = UINT32_C(0);
    for (i = UINT32_C(0); i < entry_count; ++i) {
        const uint32_t factor =
            ((uint32_t)weights[i].item_id / UINT32_C(500) == UINT32_C(90)) ?
            UINT32_C(1) : UINT32_C(2);
        total += weights[i].weight * factor;
        entries[i].item_id = weights[i].item_id;
        entries[i].cumulative_weight = total;
    }
    *total_weight = total;
    return NAGE9_DROP_OK;
}
