#ifndef NAGE9_SERVER_DROP_H
#define NAGE9_SERVER_DROP_H

#include "nage9_server_framing.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAGE9_DROP_DENOMINATOR UINT32_C(10000000)
#define NAGE9_DROP_MAX_ENTRIES UINT32_C(50)

/* New host-layout Lab structures, not the original packed six-byte records. */
typedef struct Nage9DropEntry {
    uint16_t item_id;
    uint32_t cumulative_weight;
} Nage9DropEntry;

typedef struct Nage9DropWeight {
    uint16_t item_id;
    uint32_t weight;
} Nage9DropWeight;

typedef struct Nage9DropPickResult {
    uint32_t raw_draw;
    uint32_t roll;
    uint32_t matched;
    uint32_t entry_index;
    uint32_t item_id;
} Nage9DropPickResult;

enum {
    NAGE9_DROP_OK = 0,
    NAGE9_DROP_INVALID_ARGUMENT = -1,
    NAGE9_DROP_WEIGHT_OVERFLOW = -2
};

/*
 * Exact uint32 arithmetic recovered from Map VA 0042F740 (112 native bytes).
 * state must point to one writable uint32. It advances twice per call.
 * Defensive Lab guard (not native behavior): a NULL state returns 0 and
 * nothing is advanced.
 */
NAGE9_SERVER_API uint32_t NAGE9_SERVER_CALL nage9_server_drop_rng_next(
    uint32_t *state);

/*
 * Recovered selection kernel from Map VA 0042A990, with a new validated API.
 * entry_count must be <= 50; cumulative thresholds must be nondecreasing and
 * <= 10,000,000. Equal thresholds/zero weights are valid. Entries preserve
 * their original database order. entries may be NULL only when count is zero.
 * rng_state and result must be valid writable, mutually nonoverlapping storage
 * that does not overlap entries. A valid call always advances the RNG twice,
 * including an empty group. The first threshold strictly greater than roll
 * wins. No match leaves matched=0 and entry_index=UINT32_MAX.
 * Original group addressing, caller-specific state offsets and money creation
 * are outside this standalone API; this is not an EXE/DLL replacement ABI.
 */
NAGE9_SERVER_API int32_t NAGE9_SERVER_CALL nage9_server_drop_pick(
    const Nage9DropEntry *entries,
    uint32_t entry_count,
    uint32_t *rng_state,
    Nage9DropPickResult *result);

/*
 * NEW x2 policy, not a recovered native function. Preflight the whole group,
 * double non-class-90 weights, preserve class-90 IDs 45000..45499, and build
 * cumulative entries. Reject proposed totals above 10,000,000; never clip or
 * rescale. Monetary range/amount/gop fields are not accepted or changed.
 * All arrays/output storage must be valid and mutually nonoverlapping.
 * entries remains unchanged on any error; total_weight is zero on error.
 */
NAGE9_SERVER_API int32_t NAGE9_SERVER_CALL nage9_server_drop_prepare_x2(
    const Nage9DropWeight *weights,
    uint32_t entry_count,
    Nage9DropEntry *entries,
    uint32_t *total_weight);

#ifdef __cplusplus
}
#endif
#endif
