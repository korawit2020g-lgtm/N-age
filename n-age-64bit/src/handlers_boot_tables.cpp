#include "nage64/handlers.hpp"

#include "nage64/packet_framing.hpp"

#include <algorithm>

namespace nage64 {

// Live-verified parsers for system_server -> map_server startup table packets.
// Exact layouts confirmed against 802 real wire frames captured from map30/map31.
void RegisterBootTableHandlers(PacketDispatcher& dispatcher, HandlerServices& svc) {
    // 0x0EF0 (4B): [op:u16][expected_count:u16] (live: 758 == 0x0D5B frame count)
    dispatcher.RegisterHandler(0x0EF0, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t count = 0;
        if (!r.ReadU16(count)) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.expected_d5b_entries = count;
        svc.boot_tables.received_d5b_entries = 0;
        svc.boot_tables.d5b_complete = false;
    });

    // 0x0D5B (10B x N): streaming entry chunk following 0x0EF0
    dispatcher.RegisterHandler(0x0D5B, [&svc](SessionContext&, uint16_t, std::span<const uint8_t>) {
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.received_d5b_entries++;
    });

    // 0x0EF1 (2B): end marker for 0x0D5B stream
    dispatcher.RegisterHandler(0x0EF1, [&svc](SessionContext&, uint16_t, std::span<const uint8_t>) {
        uint16_t exp = 0;
        uint32_t got = 0;
        {
            std::lock_guard<std::mutex> lock(svc.inv_mutex);
            svc.boot_tables.d5b_complete = true;
            exp = svc.boot_tables.expected_d5b_entries;
            got = svc.boot_tables.received_d5b_entries;
        }
        svc.logger.Info("table_sync", "0x0EF1 D5B stream complete received=" +
            std::to_string(got) + "/" + std::to_string(exp));
    });

    // 0x0E1A (4B): [op:u16][item_count:u16] (live: 18710 == SQL iteminfo count)
    dispatcher.RegisterHandler(0x0E1A, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t count = 0;
        if (!r.ReadU16(count)) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.expected_item_count = count;
    });

    // 0x0E85 (5B): [op:u16][map_count:u8][prod_item_count:u16] (live: 31, 18704)
    dispatcher.RegisterHandler(0x0E85, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint8_t maps = 0;
        uint16_t prod_cnt = 0;
        if (!r.ReadU8(maps) || !r.ReadU16(prod_cnt)) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.map_count = maps;
        svc.boot_tables.prod_item_count = prod_cnt;
    });

    // 0x0D83 (3B): [op:u16][drop_group_count:u8] (live: 17 == SQL NpcDrop groups)
    dispatcher.RegisterHandler(0x0D83, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint8_t groups = 0;
        if (!r.ReadU8(groups)) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.drop_group_count = groups;
        svc.boot_tables.drop_table_complete = false;
    });

    // 0x0D85 (2B): end marker for NPC drop table stream
    dispatcher.RegisterHandler(0x0D85, [&svc](SessionContext&, uint16_t, std::span<const uint8_t>) {
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.drop_table_complete = true;
    });

    // 0x0ED6 (3B): [op:u16][special_drop_count:u8] (live: 6)
    dispatcher.RegisterHandler(0x0ED6, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint8_t cnt = 0;
        if (!r.ReadU8(cnt)) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.special_drop_count = cnt;
        svc.boot_tables.special_drop_complete = false;
    });

    // 0x0ED8 (2B): end marker for special drop table stream
    dispatcher.RegisterHandler(0x0ED8, [&svc](SessionContext&, uint16_t, std::span<const uint8_t>) {
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.special_drop_complete = true;
    });

    // 0x0D5C (9118B): [op:u16][count:u16][u32 thresholds...] (live: count=150, 0, 1M, 2M, ...)
    dispatcher.RegisterHandler(0x0D5C, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t count = 0;
        if (!r.ReadU16(count)) return;
        const size_t max_avail = r.remaining() / 4u;
        const size_t take = std::min<size_t>(count, max_avail);
        std::vector<uint32_t> vals;
        vals.reserve(take);
        for (size_t i = 0; i < take; ++i) {
            uint32_t v = 0;
            if (!r.ReadU32(v)) break;
            vals.push_back(v);
        }
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.d5c_thresholds = std::move(vals);
    });

    // 0x0DFD (18B): [op:u16][u32 cost0][u32 cost1][u32 cost2]... (live: 1M, 2M, 1M)
    dispatcher.RegisterHandler(0x0DFD, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint32_t c[3]{};
        if (!r.ReadU32(c[0]) || !r.ReadU32(c[1]) || !r.ReadU32(c[2])) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.shout_costs[0] = c[0];
        svc.boot_tables.shout_costs[1] = c[1];
        svc.boot_tables.shout_costs[2] = c[2];
    });

    // 0x0D3C (63B): [op:u16][count:u16]... (live: 20)
    dispatcher.RegisterHandler(0x0D3C, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t cnt = 0;
        if (!r.ReadU16(cnt)) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.crime_table_count = cnt;
    });

    // 0x0DB5 (69B): [op:u16][count:u16]... (live: 6)
    dispatcher.RegisterHandler(0x0DB5, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t cnt = 0;
        if (!r.ReadU16(cnt)) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.license_table_count = cnt;
    });

    // 0x0F96 (4204B): [op:u16][count:u16]... (live: 200)
    dispatcher.RegisterHandler(0x0F96, [&svc](SessionContext&, uint16_t, std::span<const uint8_t> body) {
        PacketReader r(body);
        uint16_t cnt = 0;
        if (!r.ReadU16(cnt)) return;
        std::lock_guard<std::mutex> lock(svc.inv_mutex);
        svc.boot_tables.round_exp_count = cnt;
    });
}

} // namespace nage64
