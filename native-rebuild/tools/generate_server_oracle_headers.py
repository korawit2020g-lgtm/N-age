"""Convert recorded server opcode oracle JSON into C test fixtures (stdlib only)."""
from pathlib import Path
import json

TESTS=Path(__file__).resolve().parents[1]/'tests'
def cstr(value):return json.dumps(value,ensure_ascii=True)
def u32(value):
    assert 0<=value<=0xffffffff
    return f'UINT32_C({value})'
def entry_values(entries,field):
    return ','.join('{'+str(e['item_id'])+','+u32(e[field])+'}' for e in entries)

def framing():
    data=json.loads((TESTS/'server-framing-oracle.json').read_text(encoding='utf-8-sig'))
    out=['/* Generated from server-framing-oracle.json; original-opcode expectations. */',
         '#ifndef NAGE9LAB_SERVER_FRAMING_ORACLE_H','#define NAGE9LAB_SERVER_FRAMING_ORACLE_H',
         '#include <stdint.h>','#include <stddef.h>',
         'typedef struct {uint32_t payload_size;uint32_t payload_offset;const char *payload_hex;} Nage9Lab_ServerFrameOracle;',
         'typedef struct {const char *name;const char *input_hex;uint32_t capacity;uint32_t consumed;uint32_t payload_bytes;uint32_t count;const Nage9Lab_ServerFrameOracle *frames;const char *remaining_hex;} Nage9Lab_ServerFramingOracle;']
    for i,row in enumerate(data['cases']):
        frames=row['expected']['frames']
        if frames:
            out.append(f'static const Nage9Lab_ServerFrameOracle nage9lab_frames_{i}[]={{'+','.join(
                '{'+u32(f['payload_size'])+','+u32(f['payload_offset'])+','+cstr(f['payload_hex'])+'}' for f in frames)+'};')
    out.append('static const Nage9Lab_ServerFramingOracle nage9lab_server_framing_oracles[] = {')
    for i,row in enumerate(data['cases']):
        e=row['expected'];frames=f'nage9lab_frames_{i}' if e['frames'] else 'NULL'
        assert len(e['frames'])==e['packet_count']<=row['packet_capacity']
        out.append('    {'+','.join([cstr(row['name']),cstr(row['input_hex']),u32(row['packet_capacity']),u32(e['consumed_bytes']),u32(e['payload_bytes']),u32(e['packet_count']),frames,cstr(e['remaining_hex'])])+'},')
    out+=['};','#define NAGE9LAB_SERVER_FRAMING_ORACLE_COUNT (sizeof(nage9lab_server_framing_oracles)/sizeof(nage9lab_server_framing_oracles[0]))','#endif']
    (TESTS/'server_framing_oracle.h').write_text('\n'.join(out)+'\n',encoding='utf-8')
    print('Generated framing C fixtures:',len(data['cases']))

def drop():
    source=TESTS/'server-drop-oracle.json'
    if not source.is_file():
        print('Drop oracle not yet present; framing header only')
        return
    data=json.loads(source.read_text(encoding='utf-8-sig'))
    out=['/* Generated from server-drop-oracle.json. RNG/pick: opcode oracle; x2: NEW policy. */',
         '#ifndef NAGE9LAB_SERVER_DROP_ORACLE_H','#define NAGE9LAB_SERVER_DROP_ORACLE_H',
         '#include "nage9_server_drop.h"','#include <stddef.h>',
         'typedef struct {const char *name;uint32_t seed;uint32_t raw_draw;uint32_t seed_after;} Nage9Lab_ServerRngOracle;',
         'static const Nage9Lab_ServerRngOracle nage9lab_server_rng_oracles[] = {']
    for row in data['rng_cases']:
        e=row['expected'];out.append('    {'+','.join([cstr(row['name']),u32(row['seed']),u32(e['raw_draw']),u32(e['seed_after'])])+'},')
    out+=['};','#define NAGE9LAB_SERVER_RNG_ORACLE_COUNT (sizeof(nage9lab_server_rng_oracles)/sizeof(nage9lab_server_rng_oracles[0]))',
          'typedef struct {const char *name;uint32_t seed;const Nage9DropEntry *entries;uint32_t count;uint32_t raw_draw;uint32_t roll;uint32_t seed_after;uint32_t matched;uint32_t entry_index;uint32_t item_id;} Nage9Lab_ServerPickOracle;']
    for i,row in enumerate(data['pick_cases']):
        if row['entries']:out.append(f'static const Nage9DropEntry nage9lab_drop_entries_{i}[]={{'+entry_values(row['entries'],'cumulative_weight')+'};')
    out.append('static const Nage9Lab_ServerPickOracle nage9lab_server_pick_oracles[] = {')
    for i,row in enumerate(data['pick_cases']):
        e=row['expected'];entries=f'nage9lab_drop_entries_{i}' if row['entries'] else 'NULL'
        out.append('    {'+','.join([cstr(row['name']),u32(row['seed']),entries,u32(len(row['entries']))]+[u32(e[k]) for k in ('raw_draw','roll','seed_after','matched','entry_index','item_id')])+'},')
    out+=['};','#define NAGE9LAB_SERVER_PICK_ORACLE_COUNT (sizeof(nage9lab_server_pick_oracles)/sizeof(nage9lab_server_pick_oracles[0]))',
          'typedef struct {const char *name;const Nage9DropWeight *weights;uint32_t count;int32_t status;uint32_t total;const Nage9DropEntry *entries;} Nage9Lab_ServerX2Oracle;']
    for i,row in enumerate(data['x2_policy_cases']):
        if row['weights']:out.append(f'static const Nage9DropWeight nage9lab_drop_weights_{i}[]={{'+entry_values(row['weights'],'weight')+'};')
        if row['expected']['entries']:out.append(f'static const Nage9DropEntry nage9lab_x2_entries_{i}[]={{'+entry_values(row['expected']['entries'],'cumulative_weight')+'};')
    out.append('static const Nage9Lab_ServerX2Oracle nage9lab_server_x2_oracles[] = {')
    for i,row in enumerate(data['x2_policy_cases']):
        e=row['expected'];weights=f'nage9lab_drop_weights_{i}' if row['weights'] else 'NULL';entries=f'nage9lab_x2_entries_{i}' if e['entries'] else 'NULL'
        out.append('    {'+','.join([cstr(row['name']),weights,u32(len(row['weights'])),str(e['status']),u32(e['total_weight']),entries])+'},')
    out+=['};','#define NAGE9LAB_SERVER_X2_ORACLE_COUNT (sizeof(nage9lab_server_x2_oracles)/sizeof(nage9lab_server_x2_oracles[0]))','#endif']
    (TESTS/'server_drop_oracle.h').write_text('\n'.join(out)+'\n',encoding='utf-8')
    print('Generated Drop C fixtures:',len(data['rng_cases']),len(data['pick_cases']),len(data['x2_policy_cases']))

if __name__=='__main__':
    framing()
    drop()
