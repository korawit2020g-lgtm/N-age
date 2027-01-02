# Decompilation Verification: `FUN_004e1d20`, `BItem`/`TItm`/`FTItm` (`0x2878..0x2883`), and Personal Shop (`0x2A7C..0x2A93`)

Source references:
- Client decompilation: `deliverables/Nage9-Recovered-Source/client/decompiled/c/` (`functions-0001.c`, `0008.c`, `0009.c`, `0019.c`, `0020.c`, `0021.c`)
- Server decompilation: `deliverables/Nage9-Recovered-Source/server/decompiled/map_server/c/` (`functions-0010.c`, `0012.c`, `0015.c`, `0016.c`)

---

## 1. `FUN_004e1d20` — NPC Store Catalog Lookup

- **Location**: `client/decompiled/c/functions-0009.c:5758` (`FUN_004e1d20(store_ui, uint item_id)`).
- **Behavior**:
  - Iterates `local_10 = 0 .. *(int*)(this + 0x170) - 1`.
  - Each catalog entry has stride `0x18` (24 bytes), with the `u16 item_id` at `this + 0x174 + local_10 * 0x18`.
  - Returns the 0-based `store_slot` index on match, or `0xFF` if not found (`FUN_006054e0` verifies `local_10 != 0x65` before sending `0x287B`).

---

## 2. `BItem` / `TItm` / `FTItm` (`0x2878..0x2883`)

All four opcodes operate on **`inv.storage`** (`CharInfo.titem_`, 12 slots `0..11`), rather than `inv.bag` (`CharInfo.iitem_`, 18 slots `0..17`).

### 2.1 `0x2878` C->S (`112B = 0x70`) — `SendOpenBItemRequestMsg`
- Client builders: `FUN_00605a40` (`functions-0019.c:1287`), `FUN_0060a5e0`/`FUN_0060a620` (`functions-0020.c:1969`), `FUN_004cae60` (`functions-0008.c:7834`).
- Client reply handler: `FUN_004ca3d0` (`functions-0008.c:7768`).
- Server reply builders: `0x2879` (`FUN_004b05a0`), `0x287A` (`FUN_004b05e0`).
- **Wire layout (`112B`)**:
  - `[0..1]` `u16 op = 0x2878`
  - `[2]` `u8 src_slot` (`inv.storage` index `0..11`)
  - `[3]` `u8 count` (`1..18`)
  - `[4..111]` `18 × 6B` entries: `[u32 serial @+0][u8 dest_bag_slot (0..17) @+4][u8 qty @+5]`
    - Note: `FUN_004cae60` also copies the 10 sub-serials from `titem_[src_slot] + 0x138` into the `+0..+3` fields of entries `0..9`.
- **Replies**:
  - `0x2879` (`2B`): `[u16 op = 0x2879]`
  - `0x287A` (`4B`): `[u16 op = 0x287A][u16 reason]` (client checks `reason == 0x0E` for error message)
- **Server invariants**:
  - `src_slot < 12`, `inv.storage[src_slot]` holds a filled box (`42501..42507`) with `inner_item_id != 0` and stored item count `1..10`.
  - `1 <= count <= 18`, every entry has `dest_bag_slot < 18` and `qty >= 1`, no duplicate `dest_bag_slot` in the same packet, and `sum(qty) == box_count`.
  - Each destination `inv.bag[dest_bag_slot]` must be empty or hold `inner_item_id` with `Count(slot) + qty <= inner_item->stack`.
  - Preserve box sub-serials (`slot_raw[16..55]`) or assign fresh reserved DB serials (`g_store->ReserveSerials`) when creating new bag slots; clear `inv.storage[src_slot]` atomically on commit.

### 2.2 `0x287B` C->S (`10B`) — `SendBuyFTItmRequestMsg`
- Client builders: `FUN_006054e0` (`functions-0019.c:1003`), `FUN_0060a680` (`functions-0020.c:2004`), `FUN_004e4270` (`functions-0009.c:4470`).
- Client reply handler: `FUN_004e4870` (`functions-0009.c:6620`).
- Server reply builders: `0x287C` (`FUN_004b0630`), `0x287D` (`FUN_004b06b0`).
- **Wire layout (`10B`)**:
  - `[0..1]` `u16 op = 0x287B`
  - `[2..5]` `u32 npc_id`
  - `[6..7]` `u16 item_id`
  - `[8]` `u8 store_slot`
  - `[9]` `u8 dest_slot` (`inv.storage` index `0..11`)
- **Replies**:
  - `0x287C` (`66B`):
    - `[0..1]` `u16 op = 0x287C`
    - `[2..61]` `60B slot_raw`:
      - `slot_raw[0..1]`: box `item_id` (`42501..42507`)
      - `slot_raw[2..3]`: inner packed `u16 item_id` (packet `+4`, read by `FUN_004e4870:6668`)
      - `slot_raw[4..5]`: count (`10`, also read by Personal Shop `0x2A85`/`0x2A8B` for boxes)
      - `slot_raw[6..7]`: count (`10`)
      - `slot_raw[8..9]`: durability (`100`)
      - `slot_raw[10..11]`: max durability (`100`)
      - `slot_raw[16..55]`: `10 × u32` sub-item serials (packet `+0x12..+0x39`, copied by client into `titem_ + 0x138`)
      - `slot_raw[56..57]`: count (`10`)
      - `slot_raw[58..59]`: max durability (`100`)
    - `[62..65]` `u32 new_money` (packet `+0x3E`)
  - `0x287D` (`4B`): `[u16 op = 0x287D][u16 reason]`

### 2.3 `0x287E` C->S (`10B`) — `SendBuyTItmRequestMsg`
- Client builders: `FUN_00605570` (`functions-0019.c:1029`), `FUN_0060a6d0` (`functions-0020.c:2023`).
- Client reply handler: `FUN_004e4d10` (`functions-0009.c:6688`).
- Server reply builders: `0x287F` (`FUN_004b0700`), `0x2880` (`FUN_004b0750`).
- **Wire layout (`10B`)**: `[0..1] u16 op = 0x287E`, `[2..5] u32 npc_id`, `[6..7] u16 item_id`, `[8] u8 store_slot`, `[9] u8 dest_slot` (`0..11`).
- **Replies**:
  - `0x287F` (`6B`): `[u16 op = 0x287F][u32 new_money @+2]`
  - `0x2880` (`4B`): `[u16 op = 0x2880][u16 reason]`

### 2.4 `0x2881` C->S (`10B`) — `SendSellTItmRequestMsg`
- Client builders: `FUN_006055e0` (`functions-0019.c:1051`), `FUN_0060a720` (`functions-0020.c:2042`).
- Client reply handler: `FUN_004e50b0` (`functions-0009.c:6764`).
- Server reply builders: `0x2882` (`FUN_004b07a0`), `0x2883` (`FUN_004b07f0`).
- **Wire layout (`10B`)**: `[0..1] u16 op = 0x2881`, `[2..5] u32 npc_id`, `[6..7] u16 item_id`, `[8] u8 store_slot`, `[9] u8 src_slot` (`0..11`).
- **Replies**:
  - `0x2882` (`6B`): `[u16 op = 0x2882][u32 new_money @+2]`
  - `0x2883` (`4B`): `[u16 op = 0x2883][u16 reason]` (client handles `0x0D`, `0x10`, `0x13`, `0x14`)

### 2.5 Catalog & Serial Invariants
- Box items `42501..42507` (`Empty Box`..`Rare Box`) exist in `items.tsv` (`ShopTable::FindItem`).
- `BuyFTItm` / `BuyTItm` / `SellTItm` validate the NPC shop via `shop_near(npc_id) != nullptr` (`kShopRange`), checking the NPC's `Shop` items first and falling back to `ShopTable::FindItem` for `42501..42507` (and inner items).
- `peer_hub_main.cpp` reserves DB serials via `g_store->ReserveSerials` for `0x2878`, `0x287B`, and `0x287E` before dispatching.
- Money cap `2,000,000,000` (`DAT_006eec54`) is enforced without overflow.

---

## 3. Personal Shop (`0x2A7C..0x2A93`)

Verified from `client/decompiled/c/functions-0001.c` (`FUN_00404c90..00406370`), `functions-0020.c` (`FUN_006097a0..00609a40`), `functions-0021.c` (`FUN_0060c140..0060c330`), `map_server/c/functions-0010.c` (`FUN_0042e870..0042f3a0`), and `functions-0016.c` (`FUN_004b6620..004b6940`).

| Opcode | Dir | Size | Wire Layout & Notes |
| :--- | :--- | :--- | :--- |
| `0x2A7C` | S->C | `7 + len` (max `47B`) | Area shop banner (`FUN_004b6620`): `[op u16][char_id u32][title_len u8 <= 40][title]` |
| `0x2A7D` | C->S | `104B` (`0x68`) | Open shop (`FUN_006097a0`): `[op u16][title_len u8][title[40]][count u8 1..10][10 × 6B: container(2=bag,3=TItm), slot, price u32]` |
| `0x2A7E` | S->C | `2B` | Open OK (`FUN_004b66c0`) |
| `0x2A7F` | S->C | `4B` | Open Reject (`FUN_004b6700`): `[op u16][reason u16]` |
| `0x2A80` | S->C | `6B` | Area shop closed: `[op u16][seller_char_id u32]` |
| `0x2A81` | C->S | `2B` | Close shop (`FUN_0060c240`) |
| `0x2A82` | S->C | `2B` | Close OK (`FUN_004b6750`) |
| `0x2A83` | S->C | `4B` | Close Reject: `[op u16][reason u16]` |
| `0x2A84` | C->S | `6B` | Inspect shop (`FUN_0060c260`): `[op u16][seller_char_id u32]` |
| `0x2A85` | S->C | `653B` (`0x28D`) | Inspect OK (`FUN_0042f1b0`): `[op u16][count u8 <= 10][10 × 65B: slot_raw(60B), price(u32), sold_flag(u8)]` |
| `0x2A86` | S->C | `4B` | Inspect Reject (`FUN_004b6790`): `[op u16][reason u16]` |
| `0x2A87` | C->S | `6B` | Close inspect (`FUN_0060c290`): `[op u16][seller_char_id u32]` |
| `0x2A88` | S->C | `2B` | Close inspect OK (`FUN_004b67e0`) |
| `0x2A89` | S->C | `4B` | Close inspect Reject: `[op u16][reason u16]` |
| `0x2A8A` | C->S | `9B` | Buy item (`FUN_0060c2c0`): `[op u16][seller_char_id u32][shop_slot u8][container u8][dest_slot u8]` |
| `0x2A8B` | S->C | `68B` (`0x44`) | Buy OK to buyer (`FUN_0042f300`): `[op u16][container u8][dest_slot u8][slot_raw 60B][buyer_money u32 @+64]` |
| `0x2A8C` | S->C | `4B` | Buy Reject (`FUN_004b6820`): `[op u16][reason u16]` |
| `0x2A8D` | S->C | `15B` (`0x0F`) | Sold notify to seller & viewers (`FUN_0042f3a0`): `[op u16][buyer_id u32][seller_id u32][shop_slot u8][seller_money u32 @+11]` |
| `0x2A8E` | C->S | `2B` | Setup window open (`FUN_0060c310`) -> `0x2A8F` (`2B`) / `0x2A90` (`4B`) |
| `0x2A91` | C->S | `2B` | Setup window cancel (`FUN_0060c330`) -> `0x2A92` (`2B`) / `0x2A93` (`4B`) |

### Key Invariants
1. **Price & Overflow**: Each price must satisfy `0 < price <= 2,000,000,000` and `seller.money + sum(all prices) <= 2,000,000,000` on open, plus `seller.money + price <= 2,000,000,000` on buy.
2. **Viewers**: Maximum `20` (`0x14`) simultaneous viewers per shop (`FUN_0042e960`). Viewers are notified with `0x2A8D` on purchase and `0x2A80` on shop close.
3. **Slot & Serial Integrity**:
   - Buying 1 unit from a bag stack (`count > 1`) decrements the seller's stack and assigns a fresh reserved DB serial to the buyer's unit so no two distinct item instances share a serial.
   - `slot_raw[10..11]` (`max_durability`) is populated in `0x2A85` and `0x2A8B` for client `FUN_00405130` / `FUN_004054e0`.
   - Both buyer and seller are persisted via `SaveChar` on commit.
4. **Auto-Close & Lifecycle**:
   - When the last unsold item is bought, the shop auto-closes and emits `0x2A82` (seller) and `0x2A80` (area).
   - Disconnect, session takeover (`g_active_clients`), death, or map travel cleanly closes the shop and emits `0x2A80`.
   - `WorldLoop` emits `0x2A7C` after `0x0BE5` when an active shop enters AOI, and `0x2A80` when leaving AOI.
5. **Inventory & Action Locks (`InShop(char_id)`)**:
   - While a Personal Shop is active, all inventory mutations (`0x2722`, `0x2726..0x2729`, `0x2914`, `0x2872`, `0x2875`, `0x2878..0x2881`), NPC shop buy/sell, upgrade, incoming/outgoing P2P trade (`TradeTable::Start`), `GroundItems::PickUp`, movement, combat, and GM `/item`/`/warp` are rejected.
