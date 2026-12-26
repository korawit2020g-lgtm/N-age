using System.Data;
using System.Data.SqlClient;
using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace NageWeb;

public sealed partial class Db
{
    static readonly Dictionary<int, string> BaseSkillLabels = new()
    {
        [0] = "Martial (หมัด)",
        [2] = "Brandish (อาวุธ)",
        [6] = "Chakra (ESP โจมตี)",
        [7] = "Prana (ปืน/ซัพพอร์ต)"
    };

    static string FormatNpcName(object? eName, object? kName, int propId)
    {
        var en = (eName?.ToString() ?? "").Trim();
        if (en.Length > 0) return en;
        var kn = (kName?.ToString() ?? "").Trim();
        return kn.Length > 0 ? kn : $"NPC #{propId}";
    }

    static string FormatRespawnThai(int rawSeconds)
    {
        if (rawSeconds <= 0) return "-";
        // In N-Age npcinfo.recovery_time is stored in seconds (or ms if very large)
        int sec = rawSeconds > 86400 ? rawSeconds / 1000 : rawSeconds;
        if (sec < 60) return $"{sec} วินาที";
        int mins = sec / 60;
        int rem = sec % 60;
        if (mins < 60) return rem > 0 ? $"{mins} นาที {rem} วิ" : $"{mins} นาที";
        int hrs = mins / 60;
        int rMin = mins % 60;
        return rMin > 0 ? $"{hrs} ชม. {rMin} นาที" : $"{hrs} ชั่วโมง";
    }

    static string CleanShortQuery(string? q)
    {
        var s = (q ?? "").Trim();
        return s.Length > 64 ? s[..64] : s;
    }

    const string NpcPosUnpivotCte = """
        SELECT p.posindex, p.map, p.cx, p.cz, p.minx, p.minz, p.maxx, p.maxz, v.npc_id, v.npc_n
        FROM {0}NpcPos p
        CROSS APPLY (VALUES
            (p.npc_id1, p.npc_n1),(p.npc_id2, p.npc_n2),(p.npc_id3, p.npc_n3),(p.npc_id4, p.npc_n4),(p.npc_id5, p.npc_n5),
            (p.npc_id6, p.npc_n6),(p.npc_id7, p.npc_n7),(p.npc_id8, p.npc_n8),(p.npc_id9, p.npc_n9),(p.npc_id10, p.npc_n10)
        ) v(npc_id, npc_n)
        WHERE v.npc_id > 0 AND v.npc_n > 0
        """;

    public async Task<object> GetDatabaseSummary()
    {
        var counts = (await Query(
            $"SELECT (SELECT COUNT(mid) FROM {G}mapprop) AS mapsCount," +
            $"(SELECT COUNT(propid) FROM {G}npcinfo) AS monstersCount," +
            $"(SELECT COUNT(ItemID) FROM {G}iteminfo) AS itemsCount," +
            $"(SELECT COUNT(charPropID) FROM {G}CharInfo WHERE used=1) AS playersCount"))[0];
        int bossesCount = 0;
        try
        {
            var b = await Query($"SELECT COUNT(DISTINCT npcpropid) AS c FROM {G}BossQuest");
            bossesCount = Convert.ToInt32(b[0]["c"] ?? 0);
        }
        catch { }
        string discordUrl = "";
        try
        {
            var sRow = await Query($"SELECT TOP 1 DiscordUrl FROM {W}ShopSettings WHERE Id=1");
            if (sRow.Count > 0) discordUrl = (sRow[0]["DiscordUrl"]?.ToString() ?? "").Trim();
        }
        catch { }
        return new
        {
            mapsCount = Convert.ToInt32(counts["mapsCount"] ?? 0),
            monstersCount = Convert.ToInt32(counts["monstersCount"] ?? 0),
            itemsCount = Convert.ToInt32(counts["itemsCount"] ?? 0),
            playersCount = Convert.ToInt32(counts["playersCount"] ?? 0),
            bossesCount,
            discordUrl
        };
    }

    public async Task<object> GetDatabaseMaps(string? q)
    {
        string term = CleanShortQuery(q);
        bool hasId = int.TryParse(term, NumberStyles.Integer, CultureInfo.InvariantCulture, out int midSearch);
        var unpivot = string.Format(NpcPosUnpivotCte, G);
        var rows = await Query(
            $";WITH Spawns AS ({unpivot}) " +
            $"SELECT m.mid, RTRIM(m.mapname) AS mapname, m.city, m.px, m.pz, " +
            $"ISNULL(COUNT(DISTINCT s.npc_id), 0) AS monsterSpecies, " +
            $"ISNULL(SUM(s.npc_n), 0) AS totalSpawns, " +
            $"ISNULL(COUNT(DISTINCT s.posindex), 0) AS spawnZones " +
            $"FROM {G}mapprop m " +
            $"LEFT JOIN Spawns s ON s.map = m.mid " +
            $"WHERE (@q = N'' OR m.mapname LIKE @like ESCAPE '~' OR (@hasId = 1 AND m.mid = @mid)) " +
            $"GROUP BY m.mid, m.mapname, m.city, m.px, m.pz " +
            $"ORDER BY m.mid",
            P("@q", term, SqlDbType.NVarChar, 64),
            P("@like", Like(term), SqlDbType.NVarChar, 150),
            P("@hasId", hasId ? 1 : 0, SqlDbType.Int),
            P("@mid", hasId ? midSearch : -1, SqlDbType.Int));
        var maps = rows.Select(r => new
        {
            mid = Convert.ToInt32(r["mid"]),
            mapName = (r["mapname"]?.ToString() ?? "").Trim(),
            city = Convert.ToInt32(r["city"] ?? 0),
            px = Convert.ToInt32(r["px"] ?? 0),
            pz = Convert.ToInt32(r["pz"] ?? 0),
            monsterSpecies = Convert.ToInt32(r["monsterSpecies"] ?? 0),
            totalSpawns = Convert.ToInt32(r["totalSpawns"] ?? 0),
            spawnZones = Convert.ToInt32(r["spawnZones"] ?? 0)
        }).ToList();
        return new { maps };
    }

    public async Task<object> GetDatabaseMapInfo(int mid)
    {
        if (mid < 0 || mid > 10000) throw new ApiError(400, "รหัสแผนที่ไม่ถูกต้อง");
        var mapRows = await Query(
            $"SELECT TOP 1 mid, RTRIM(mapname) AS mapname, city, px, pz, logx, logz FROM {G}mapprop WHERE mid=@mid",
            P("@mid", mid, SqlDbType.Int));
        if (mapRows.Count != 1) throw new ApiError(404, "ไม่พบแผนที่นี้ในฐานข้อมูล");
        var mr = mapRows[0];

        var unpivot = string.Format(NpcPosUnpivotCte, G);
        bool hasBossQuest = true;
        List<Dictionary<string, object?>> mobRows;
        try
        {
            mobRows = await Query(
                $";WITH Spawns AS ({unpivot}) " +
                $"SELECT n.propid, n.k_name, n.e_name, n.level, n.ap, n.dp, n.hp, n.exp, n.recovery_time, n.norm_drop, n.spec_drop, " +
                $"SUM(s.npc_n) AS spawnCount, COUNT(*) AS zoneCount, " +
                $"CASE WHEN EXISTS(SELECT 1 FROM {G}BossQuest b WHERE b.npcpropid = n.propid) THEN 1 ELSE 0 END AS isBoss " +
                $"FROM Spawns s " +
                $"JOIN {G}npcinfo n ON n.propid = s.npc_id " +
                $"WHERE s.map = @mid " +
                $"GROUP BY n.propid, n.k_name, n.e_name, n.level, n.ap, n.dp, n.hp, n.exp, n.recovery_time, n.norm_drop, n.spec_drop " +
                $"ORDER BY n.level, n.propid",
                P("@mid", mid, SqlDbType.Int));
        }
        catch (SqlException ex) when (ex.Number is 208 or 229)
        {
            hasBossQuest = false;
            mobRows = await Query(
                $";WITH Spawns AS ({unpivot}) " +
                $"SELECT n.propid, n.k_name, n.e_name, n.level, n.ap, n.dp, n.hp, n.exp, n.recovery_time, n.norm_drop, n.spec_drop, " +
                $"SUM(s.npc_n) AS spawnCount, COUNT(*) AS zoneCount, 0 AS isBoss " +
                $"FROM Spawns s " +
                $"JOIN {G}npcinfo n ON n.propid = s.npc_id " +
                $"WHERE s.map = @mid " +
                $"GROUP BY n.propid, n.k_name, n.e_name, n.level, n.ap, n.dp, n.hp, n.exp, n.recovery_time, n.norm_drop, n.spec_drop " +
                $"ORDER BY n.level, n.propid",
                P("@mid", mid, SqlDbType.Int));
        }

        var monsters = mobRows.Select(r =>
        {
            int pid = Convert.ToInt32(r["propid"]);
            int rec = Convert.ToInt32(r["recovery_time"] ?? 0);
            return new
            {
                propId = pid,
                name = FormatNpcName(r["e_name"], r["k_name"], pid),
                level = Convert.ToInt32(r["level"] ?? 0),
                ap = Convert.ToInt32(r["ap"] ?? 0),
                dp = Convert.ToInt32(r["dp"] ?? 0),
                hp = Convert.ToInt32(r["hp"] ?? 0),
                exp = Convert.ToInt64(r["exp"] ?? 0),
                respawnSec = rec,
                respawnText = FormatRespawnThai(rec),
                normDrop = Convert.ToInt32(r["norm_drop"] ?? 0),
                specDrop = Convert.ToInt32(r["spec_drop"] ?? 0),
                spawnCount = Convert.ToInt32(r["spawnCount"] ?? 0),
                zoneCount = Convert.ToInt32(r["zoneCount"] ?? 0),
                isBoss = hasBossQuest && Convert.ToInt32(r["isBoss"] ?? 0) == 1
            };
        }).ToList();

        var zoneRaw = await Query(
            $"SELECT posindex, cx, cz, minx, minz, maxx, maxz, npc_id1, npc_n1, npc_id2, npc_n2, npc_id3, npc_n3, npc_id4, npc_n4, npc_id5, npc_n5, npc_id6, npc_n6, npc_id7, npc_n7, npc_id8, npc_n8, npc_id9, npc_n9, npc_id10, npc_n10 " +
            $"FROM {G}NpcPos WHERE map=@mid ORDER BY posindex",
            P("@mid", mid, SqlDbType.Int));

        var mobNameMap = monsters.ToDictionary(m => m.propId, m => m.name);
        var zones = new List<object>(zoneRaw.Count);
        foreach (var zr in zoneRaw)
        {
            var entries = new List<object>();
            for (int k = 1; k <= 10; k++)
            {
                int nid = Convert.ToInt32(zr[$"npc_id{k}"] ?? 0);
                int nn = Convert.ToInt32(zr[$"npc_n{k}"] ?? 0);
                if (nid > 0 && nn > 0)
                {
                    entries.Add(new { propId = nid, count = nn, name = mobNameMap.TryGetValue(nid, out var nm) ? nm : $"NPC #{nid}" });
                }
            }
            if (entries.Count == 0) continue;
            zones.Add(new
            {
                posIndex = Convert.ToInt32(zr["posindex"]),
                cx = Math.Round(Convert.ToDouble(zr["cx"] ?? 0), 1),
                cz = Math.Round(Convert.ToDouble(zr["cz"] ?? 0), 1),
                minX = Math.Round(Convert.ToDouble(zr["minx"] ?? 0), 1),
                minZ = Math.Round(Convert.ToDouble(zr["minz"] ?? 0), 1),
                maxX = Math.Round(Convert.ToDouble(zr["maxx"] ?? 0), 1),
                maxZ = Math.Round(Convert.ToDouble(zr["maxz"] ?? 0), 1),
                spawns = entries
            });
        }

        return new
        {
            map = new
            {
                mid = Convert.ToInt32(mr["mid"]),
                mapName = (mr["mapname"]?.ToString() ?? "").Trim(),
                city = Convert.ToInt32(mr["city"] ?? 0),
                px = Convert.ToInt32(mr["px"] ?? 0),
                pz = Convert.ToInt32(mr["pz"] ?? 0),
                logx = Convert.ToInt32(mr["logx"] ?? 0),
                logz = Convert.ToInt32(mr["logz"] ?? 0)
            },
            monsters,
            zones
        };
    }

    public async Task<object> GetDatabaseMonsters(string? q, int page, int pageSize, bool bossOnly)
    {
        page = Math.Max(1, page);
        pageSize = Math.Clamp(pageSize, 10, 50);
        int offset = (page - 1) * pageSize;
        string term = CleanShortQuery(q);
        bool hasId = int.TryParse(term, NumberStyles.Integer, CultureInfo.InvariantCulture, out int idSearch);

        string bossExpr = $"EXISTS(SELECT 1 FROM {G}BossQuest b WHERE b.npcpropid = n.propid)";
        string where = "WHERE (@q = N'' OR n.e_name LIKE @like ESCAPE '~' OR n.k_name LIKE @like ESCAPE '~' OR (@hasId = 1 AND n.propid = @id))";
        if (bossOnly) where += $" AND ({bossExpr})";

        int total;
        List<Dictionary<string, object?>> rows;
        try
        {
            total = Convert.ToInt32((await Query(
                $"SELECT COUNT(*) AS cnt FROM {G}npcinfo n {where}",
                P("@q", term, SqlDbType.NVarChar, 64),
                P("@like", Like(term), SqlDbType.NVarChar, 150),
                P("@hasId", hasId ? 1 : 0, SqlDbType.Int),
                P("@id", hasId ? idSearch : -1, SqlDbType.Int)))[0]["cnt"] ?? 0);

            rows = await Query(
                $"SELECT n.propid, n.k_name, n.e_name, n.level, n.ap, n.dp, n.hp, n.exp, n.recovery_time, n.norm_drop, n.spec_drop, " +
                $"CASE WHEN {bossExpr} THEN 1 ELSE 0 END AS isBoss " +
                $"FROM {G}npcinfo n {where} " +
                $"ORDER BY n.level, n.propid OFFSET @off ROWS FETCH NEXT @take ROWS ONLY",
                P("@q", term, SqlDbType.NVarChar, 64),
                P("@like", Like(term), SqlDbType.NVarChar, 150),
                P("@hasId", hasId ? 1 : 0, SqlDbType.Int),
                P("@id", hasId ? idSearch : -1, SqlDbType.Int),
                P("@off", offset, SqlDbType.Int),
                P("@take", pageSize, SqlDbType.Int));
        }
        catch (SqlException ex) when (ex.Number is 208 or 229)
        {
            if (bossOnly) return new { page, pageSize, total = 0, totalPages = 0, monsters = Array.Empty<object>() };
            string fbWhere = "WHERE (@q = N'' OR n.e_name LIKE @like ESCAPE '~' OR n.k_name LIKE @like ESCAPE '~' OR (@hasId = 1 AND n.propid = @id))";
            total = Convert.ToInt32((await Query(
                $"SELECT COUNT(*) AS cnt FROM {G}npcinfo n {fbWhere}",
                P("@q", term, SqlDbType.NVarChar, 64),
                P("@like", Like(term), SqlDbType.NVarChar, 150),
                P("@hasId", hasId ? 1 : 0, SqlDbType.Int),
                P("@id", hasId ? idSearch : -1, SqlDbType.Int)))[0]["cnt"] ?? 0);
            rows = await Query(
                $"SELECT n.propid, n.k_name, n.e_name, n.level, n.ap, n.dp, n.hp, n.exp, n.recovery_time, n.norm_drop, n.spec_drop, 0 AS isBoss " +
                $"FROM {G}npcinfo n {fbWhere} " +
                $"ORDER BY n.level, n.propid OFFSET @off ROWS FETCH NEXT @take ROWS ONLY",
                P("@q", term, SqlDbType.NVarChar, 64),
                P("@like", Like(term), SqlDbType.NVarChar, 150),
                P("@hasId", hasId ? 1 : 0, SqlDbType.Int),
                P("@id", hasId ? idSearch : -1, SqlDbType.Int),
                P("@off", offset, SqlDbType.Int),
                P("@take", pageSize, SqlDbType.Int));
        }

        var monsters = rows.Select(r =>
        {
            int pid = Convert.ToInt32(r["propid"]);
            int rec = Convert.ToInt32(r["recovery_time"] ?? 0);
            return new
            {
                propId = pid,
                name = FormatNpcName(r["e_name"], r["k_name"], pid),
                level = Convert.ToInt32(r["level"] ?? 0),
                ap = Convert.ToInt32(r["ap"] ?? 0),
                dp = Convert.ToInt32(r["dp"] ?? 0),
                hp = Convert.ToInt32(r["hp"] ?? 0),
                exp = Convert.ToInt64(r["exp"] ?? 0),
                respawnSec = rec,
                respawnText = FormatRespawnThai(rec),
                normDrop = Convert.ToInt32(r["norm_drop"] ?? 0),
                specDrop = Convert.ToInt32(r["spec_drop"] ?? 0),
                isBoss = Convert.ToInt32(r["isBoss"] ?? 0) == 1
            };
        }).ToList();

        return new { page, pageSize, total, totalPages = (int)Math.Ceiling(total / (double)pageSize), monsters };
    }

    public async Task<object> GetDatabaseMonsterInfo(int propId)
    {
        if (propId < 1 || propId > 1000000) throw new ApiError(400, "รหัสมอนสเตอร์ไม่ถูกต้อง");
        var rows = await Query(
            $"SELECT TOP 1 propid, k_name, e_name, level, [str], dex, esp, spt, [int], ap, dp, hp, exp, recovery_time, attack_time, find_dist, run_dist, npc_speed, critical, norm_drop, spec_drop, model_index " +
            $"FROM {G}npcinfo WHERE propid=@id",
            P("@id", propId, SqlDbType.Int));
        if (rows.Count != 1) throw new ApiError(404, "ไม่พบข้อมูลมอนสเตอร์นี้");
        var r = rows[0];
        int normDrop = Convert.ToInt32(r["norm_drop"] ?? 0);
        int specDrop = Convert.ToInt32(r["spec_drop"] ?? 0);
        int rec = Convert.ToInt32(r["recovery_time"] ?? 0);

        bool isBoss = false;
        try
        {
            var bq = await Query($"SELECT COUNT(*) AS c FROM {G}BossQuest WHERE npcpropid=@id", P("@id", propId, SqlDbType.Int));
            isBoss = Convert.ToInt32(bq[0]["c"] ?? 0) > 0;
        }
        catch { }

        var drops = new List<object>();
        if (normDrop > 0)
        {
            try
            {
                var dRows = await Query(
                    $"SELECT d.itemid, RTRIM(i.ItemName) AS itemName, d.prob, d.minMoney, d.maxMoney, d.gop " +
                    $"FROM {G}NpcDrop d LEFT JOIN {G}iteminfo i ON i.ItemID = d.itemid " +
                    $"WHERE d.dropid = @did ORDER BY d.prob DESC, d.di",
                    P("@did", normDrop, SqlDbType.Int));
                foreach (var dr in dRows)
                {
                    int iid = Convert.ToInt32(dr["itemid"] ?? 0);
                    int prob = Convert.ToInt32(dr["prob"] ?? 0);
                    bool isMoney = iid >= 45000 && iid <= 45499;
                    drops.Add(new
                    {
                        itemId = iid,
                        itemName = isMoney ? "เงิน (Money)" : ThaiItemNames.Resolve(iid, dr["itemName"]?.ToString()),
                        isMoney,
                        probRaw = prob,
                        probPercent = Math.Round(prob / 100000.0, 3),
                        minMoney = Convert.ToInt32(dr["minMoney"] ?? 0),
                        maxMoney = Convert.ToInt32(dr["maxMoney"] ?? 0),
                        gop = Convert.ToInt32(dr["gop"] ?? 0)
                    });
                }
            }
            catch (SqlException ex) when (ex.Number is 208 or 229) { }
        }

        var bossDrops = new List<object>();
        if (specDrop > 0)
        {
            try
            {
                var bdRows = await Query(
                    $"SELECT d.itemid, RTRIM(i.ItemName) AS itemName, d.maxTerm, d.minMoney, d.maxMoney, d.gop " +
                    $"FROM {G}BossDrop d LEFT JOIN {G}iteminfo i ON i.ItemID = d.itemid " +
                    $"WHERE d.dropid = @did ORDER BY d.di",
                    P("@did", specDrop, SqlDbType.Int));
                foreach (var dr in bdRows)
                {
                    int iid = Convert.ToInt32(dr["itemid"] ?? 0);
                    bool isMoney = iid >= 45000 && iid <= 45499;
                    bossDrops.Add(new
                    {
                        itemId = iid,
                        itemName = isMoney ? "เงิน (Money)" : ThaiItemNames.Resolve(iid, dr["itemName"]?.ToString()),
                        isMoney,
                        maxTerm = Convert.ToInt32(dr["maxTerm"] ?? 0),
                        minMoney = Convert.ToInt32(dr["minMoney"] ?? 0),
                        maxMoney = Convert.ToInt32(dr["maxMoney"] ?? 0),
                        gop = Convert.ToInt32(dr["gop"] ?? 0)
                    });
                }
            }
            catch (SqlException ex) when (ex.Number is 208 or 229) { }
        }

        var unpivot = string.Format(NpcPosUnpivotCte, G);
        var spawnMapsRows = await Query(
            $";WITH Spawns AS ({unpivot}) " +
            $"SELECT m.mid, RTRIM(m.mapname) AS mapname, SUM(s.npc_n) AS totalCount, COUNT(*) AS zoneCount " +
            $"FROM Spawns s JOIN {G}mapprop m ON m.mid = s.map " +
            $"WHERE s.npc_id = @id " +
            $"GROUP BY m.mid, m.mapname ORDER BY m.mid",
            P("@id", propId, SqlDbType.Int));
        var spawnMaps = spawnMapsRows.Select(s => new
        {
            mid = Convert.ToInt32(s["mid"]),
            mapName = (s["mapname"]?.ToString() ?? "").Trim(),
            totalCount = Convert.ToInt32(s["totalCount"] ?? 0),
            zoneCount = Convert.ToInt32(s["zoneCount"] ?? 0)
        }).ToList();

        return new
        {
            monster = new
            {
                propId,
                name = FormatNpcName(r["e_name"], r["k_name"], propId),
                level = Convert.ToInt32(r["level"] ?? 0),
                str = Convert.ToInt32(r["str"] ?? 0),
                dex = Convert.ToInt32(r["dex"] ?? 0),
                esp = Convert.ToInt32(r["esp"] ?? 0),
                spt = Convert.ToInt32(r["spt"] ?? 0),
                intel = Convert.ToInt32(r["int"] ?? 0),
                ap = Convert.ToInt32(r["ap"] ?? 0),
                dp = Convert.ToInt32(r["dp"] ?? 0),
                hp = Convert.ToInt32(r["hp"] ?? 0),
                exp = Convert.ToInt64(r["exp"] ?? 0),
                respawnSec = rec,
                respawnText = FormatRespawnThai(rec),
                attackTime = Convert.ToInt32(r["attack_time"] ?? 0),
                findDist = Convert.ToInt32(r["find_dist"] ?? 0),
                runDist = Convert.ToInt32(r["run_dist"] ?? 0),
                npcSpeed = Convert.ToInt32(r["npc_speed"] ?? 0),
                critical = Math.Round(Convert.ToDouble(r["critical"] ?? 0), 2),
                normDrop,
                specDrop,
                modelIndex = Convert.ToInt32(r["model_index"] ?? 0),
                isBoss
            },
            drops,
            bossDrops,
            spawnMaps
        };
    }

    public async Task<object> GetDatabaseItems(string? q, string? category, string? cls, int page, int pageSize)
    {
        page = Math.Max(1, page);
        pageSize = Math.Clamp(pageSize, 10, 50);
        int offset = (page - 1) * pageSize;
        string term = CleanShortQuery(q);
        bool hasId = int.TryParse(term, NumberStyles.Integer, CultureInfo.InvariantCulture, out int idSearch);

        string catClause = (category ?? "all").Trim().ToLowerInvariant() switch
        {
            "weapon" => "AND attack > 0",
            "armor" => "AND defence > 0 AND attack = 0",
            "consumable" => "AND maxcount > 1",
            "vehicle" => "AND ItemID BETWEEN 41000 AND 41999",
            "fashion" => "AND ItemID BETWEEN 33000 AND 39999",
            "misc" => "AND attack = 0 AND defence = 0 AND maxcount <= 1 AND ItemID NOT BETWEEN 33000 AND 39999 AND ItemID NOT BETWEEN 41000 AND 41999",
            _ => ""
        };
        string clsClause = (cls ?? "all").Trim().ToLowerInvariant() switch
        {
            "martial" => "AND need_mat > 0",
            "brandish" => "AND need_bra > 0",
            "chakra" => "AND (need_chakra > 0 OR need_esp > 0)",
            "prana" => "AND (need_prana > 0 OR need_spt > 0)",
            _ => ""
        };

        bool hasThai = Regex.IsMatch(term, @"[\u0E00-\u0E7F]");
        int[] thaiIds = hasThai ? ThaiItemNames.SearchIds(term, 200) : [];
        var extraParams = new List<SqlParameter>();
        string thaiClause = "";
        if (thaiIds.Length > 0)
        {
            var tnames = new List<string>(thaiIds.Length);
            for (int ti = 0; ti < thaiIds.Length; ti++)
            {
                string pn = $"@th{ti}";
                tnames.Add(pn);
                extraParams.Add(P(pn, thaiIds[ti], SqlDbType.Int));
            }
            thaiClause = $" OR ItemID IN ({string.Join(",", tnames)})";
        }

        string where = $"WHERE (@q = N'' OR ItemName LIKE @like ESCAPE '~' OR (@hasId = 1 AND ItemID = @id){thaiClause}) {catClause} {clsClause}";
        var countParams = new List<SqlParameter>
        {
            P("@q", term, SqlDbType.NVarChar, 64),
            P("@like", Like(term), SqlDbType.NVarChar, 150),
            P("@hasId", hasId ? 1 : 0, SqlDbType.Int),
            P("@id", hasId ? idSearch : -1, SqlDbType.Int)
        };
        countParams.AddRange(extraParams.Select(p => new SqlParameter(p.ParameterName, p.SqlDbType) { Value = p.Value }));
        int total = Convert.ToInt32((await Query(
            $"SELECT COUNT(*) AS cnt FROM {G}iteminfo {where}",
            countParams.ToArray()))[0]["cnt"] ?? 0);

        var listParams = new List<SqlParameter>
        {
            P("@q", term, SqlDbType.NVarChar, 64),
            P("@like", Like(term), SqlDbType.NVarChar, 150),
            P("@hasId", hasId ? 1 : 0, SqlDbType.Int),
            P("@id", hasId ? idSearch : -1, SqlDbType.Int),
            P("@off", offset, SqlDbType.Int),
            P("@take", pageSize, SqlDbType.Int)
        };
        listParams.AddRange(extraParams.Select(p => new SqlParameter(p.ParameterName, p.SqlDbType) { Value = p.Value }));
        var rows = await Query(
            $"SELECT ItemID, RTRIM(ItemName) AS ItemName, catag, item_part, attack, defence, durability, maxcount, Buy_Price, repair, " +
            $"need_str, need_dex, need_esp, need_spt, need_int, need_mat, need_bra, need_chakra, need_prana " +
            $"FROM {G}iteminfo {where} " +
            $"ORDER BY ItemID OFFSET @off ROWS FETCH NEXT @take ROWS ONLY",
            listParams.ToArray());

        var items = rows.Select(r => new
        {
            itemId = Convert.ToInt32(r["ItemID"]),
            name = ThaiItemNames.Resolve(Convert.ToInt32(r["ItemID"]), r["ItemName"]?.ToString()),
            catag = Convert.ToInt32(Math.Round(Convert.ToDouble(r["catag"] ?? 0))),
            itemPart = Convert.ToInt32(Math.Round(Convert.ToDouble(r["item_part"] ?? 0))),
            attack = Convert.ToInt32(Math.Round(Convert.ToDouble(r["attack"] ?? 0))),
            defence = Convert.ToInt32(Math.Round(Convert.ToDouble(r["defence"] ?? 0))),
            durability = Convert.ToInt32(Math.Round(Convert.ToDouble(r["durability"] ?? 0))),
            maxCount = Convert.ToInt32(Math.Round(Convert.ToDouble(r["maxcount"] ?? 1))),
            buyPrice = Convert.ToInt64(Math.Round(Convert.ToDouble(r["Buy_Price"] ?? 0))),
            repair = Convert.ToInt32(Math.Round(Convert.ToDouble(r["repair"] ?? 0))),
            needStr = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_str"] ?? 0))),
            needDex = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_dex"] ?? 0))),
            needEsp = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_esp"] ?? 0))),
            needSpt = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_spt"] ?? 0))),
            needInt = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_int"] ?? 0))),
            needMat = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_mat"] ?? 0))),
            needBra = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_bra"] ?? 0))),
            needChakra = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_chakra"] ?? 0))),
            needPrana = Convert.ToInt32(Math.Round(Convert.ToDouble(r["need_prana"] ?? 0)))
        }).ToList();

        return new { page, pageSize, total, totalPages = (int)Math.Ceiling(total / (double)pageSize), items };
    }

    public async Task<object> GetDatabaseItemInfo(int itemId)
    {
        if (itemId < 1 || itemId > 65535) throw new ApiError(400, "รหัสไอเทมไม่ถูกต้อง");
        var rows = await Query(
            $"SELECT TOP 1 ItemID, RTRIM(ItemName) AS ItemName, catag, item_part, Buy_Price, attack, defence, durability, stamina, SP, HP, maxcount, repair, " +
            $"add_Str, add_Dex, add_INT, add_esp, add_spt, add_chakra, add_prana, inc_HP, inc_Sta, inc_Sp, " +
            $"bAddMartial, bAddBrandish, bAddDodge, bAddTactic, bAddAp, bAddDp, bAddHitPer, bAddDefPer, bAddApPer, bAttSpeed, bRun, " +
            $"need_str, need_dex, need_esp, need_spt, need_int, need_mat, need_bra, need_chakra, need_prana, upgrade_flag, hero_flag " +
            $"FROM {G}iteminfo WHERE ItemID=@id",
            P("@id", itemId, SqlDbType.Int));
        if (rows.Count != 1) throw new ApiError(404, "ไม่พบไอเทมนี้ในฐานข้อมูล");
        var r = rows[0];
        static int I(object? v) => Convert.ToInt32(Math.Round(Convert.ToDouble(v ?? 0)));

        var droppedBy = new List<object>();
        try
        {
            var dr = await Query(
                $"SELECT TOP 50 n.propid, n.k_name, n.e_name, n.level, d.prob " +
                $"FROM {G}NpcDrop d JOIN {G}npcinfo n ON n.norm_drop = d.dropid " +
                $"WHERE d.itemid = @id ORDER BY d.prob DESC, n.level, n.propid",
                P("@id", itemId, SqlDbType.Int));
            foreach (var x in dr)
            {
                int pid = Convert.ToInt32(x["propid"]);
                int prob = Convert.ToInt32(x["prob"] ?? 0);
                droppedBy.Add(new
                {
                    source = "normal",
                    propId = pid,
                    name = FormatNpcName(x["e_name"], x["k_name"], pid),
                    level = Convert.ToInt32(x["level"] ?? 0),
                    probPercent = Math.Round(prob / 100000.0, 3)
                });
            }
        }
        catch (SqlException ex) when (ex.Number is 208 or 229) { }

        try
        {
            var bdr = await Query(
                $"SELECT TOP 20 n.propid, n.k_name, n.e_name, n.level, d.maxTerm " +
                $"FROM {G}BossDrop d JOIN {G}npcinfo n ON n.spec_drop = d.dropid " +
                $"WHERE d.itemid = @id ORDER BY n.level, n.propid",
                P("@id", itemId, SqlDbType.Int));
            foreach (var x in bdr)
            {
                int pid = Convert.ToInt32(x["propid"]);
                droppedBy.Add(new
                {
                    source = "boss",
                    propId = pid,
                    name = FormatNpcName(x["e_name"], x["k_name"], pid),
                    level = Convert.ToInt32(x["level"] ?? 0),
                    probPercent = (double?)null,
                    maxTerm = Convert.ToInt32(x["maxTerm"] ?? 0)
                });
            }
        }
        catch (SqlException ex) when (ex.Number is 208 or 229) { }

        var stores = new List<object>();
        try
        {
            var sr = await Query(
                $"SELECT TOP 20 si.storeid, RTRIM(s.store_name) AS store_name, s.map, RTRIM(m.mapname) AS mapname, si.maxstored " +
                $"FROM {G}StoreItem si LEFT JOIN {G}StoreInfo s ON s.storeIndex = si.storeid LEFT JOIN {G}mapprop m ON m.mid = s.map " +
                $"WHERE si.itemid = @id AND si.maxstored > 0 ORDER BY si.storeid",
                P("@id", itemId, SqlDbType.Int));
            foreach (var x in sr)
            {
                stores.Add(new
                {
                    storeId = Convert.ToInt32(x["storeid"] ?? 0),
                    storeName = (x["store_name"]?.ToString() ?? "").Trim(),
                    mapId = x["map"] == null ? (int?)null : Convert.ToInt32(x["map"]),
                    mapName = (x["mapname"]?.ToString() ?? "").Trim(),
                    maxStored = Convert.ToInt32(x["maxstored"] ?? 0)
                });
            }
        }
        catch (SqlException ex) when (ex.Number is 208 or 229) { }

        static double ClampRangePct(int min, int max, int rating)
        {
            if (rating <= 0 || min >= rating || max < min) return 0.0;
            int lo = Math.Max(min, 0);
            int hi = Math.Min(max, rating - 1);
            if (hi < lo) return 0.0;
            return Math.Round((hi - lo + 1) * 100.0 / rating, 4);
        }

        var upgradeProbs = new List<object>();
        try
        {
            var pr = await Query(
                $"SELECT upgrade, rating, upgrade_Min, upgrade_Max, same_Min, same_Max, lost_min, lost_Max, cost " +
                $"FROM {G}UpgradeProb WHERE upgrade BETWEEN 0 AND 8 ORDER BY upgrade");
            foreach (var x in pr)
            {
                int upg = Convert.ToInt32(x["upgrade"] ?? 0);
                int rating = Convert.ToInt32(x["rating"] ?? 0);
                upgradeProbs.Add(new
                {
                    targetLevel = upg + 1,
                    upgrade = upg,
                    rating,
                    cost = Convert.ToInt32(x["cost"] ?? 0),
                    successPct = ClampRangePct(Convert.ToInt32(x["upgrade_Min"] ?? 0), Convert.ToInt32(x["upgrade_Max"] ?? -1), rating),
                    samePct = ClampRangePct(Convert.ToInt32(x["same_Min"] ?? 0), Convert.ToInt32(x["same_Max"] ?? -1), rating),
                    lostPct = ClampRangePct(Convert.ToInt32(x["lost_min"] ?? 0), Convert.ToInt32(x["lost_Max"] ?? -1), rating)
                });
            }
        }
        catch (SqlException ex) when (ex.Number is 208 or 229) { }

        var upgradeStages = new List<object>();
        try
        {
            var stageCols = new Dictionary<int, string[]>();
            stageCols[1] = Enumerable.Range(1, 20).Select(n => $"add1_{n}").ToArray();
            stageCols[2] = Enumerable.Range(1, 15).Select(n => $"add2_{n}").ToArray();
            for (int st = 3; st <= 7; st++)
                stageCols[st] = Enumerable.Range(1, 10).Select(n => $"add{st}_{n}").ToArray();

            var allCols = stageCols.OrderBy(kv => kv.Key).SelectMany(kv => kv.Value).ToArray();
            var uiRows = await Query(
                $"SELECT TOP 1 {string.Join(", ", allCols)} FROM {G}UpgradeInfo WHERE ItemID=@id",
                P("@id", itemId, SqlDbType.Int));
            if (uiRows.Count == 1)
            {
                var uRow = uiRows[0];
                var stageIds = new Dictionary<int, List<int>>();
                var distinctVariantIds = new HashSet<int>();
                for (int st = 1; st <= 7; st++)
                {
                    var idsForStage = new List<int>();
                    foreach (var col in stageCols[st])
                    {
                        int vid = Convert.ToInt32(uRow[col] ?? 0);
                        if (vid > 0 && !idsForStage.Contains(vid))
                        {
                            idsForStage.Add(vid);
                            distinctVariantIds.Add(vid);
                        }
                    }
                    stageIds[st] = idsForStage;
                }

                var variantMap = new Dictionary<int, object>();
                if (distinctVariantIds.Count > 0)
                {
                    var idList = distinctVariantIds.OrderBy(v => v).ToList();
                    var ps = idList.Select((vid, idx) => P($"@u{idx}", vid, SqlDbType.Int)).ToArray();
                    var vRows = await Query(
                        $"SELECT ItemID, RTRIM(ItemName) AS ItemName, attack, defence, add_Str, add_Dex, add_INT, add_esp, add_spt, inc_HP, inc_Sta, inc_Sp, bAddAp, bAddDp, bAddMartial, bAddBrandish " +
                        $"FROM {G}iteminfo WHERE ItemID IN ({string.Join(", ", ps.Select(p => p.ParameterName))})",
                        ps);
                    foreach (var vr in vRows)
                    {
                        int vid = I(vr["ItemID"]);
                        variantMap[vid] = new
                        {
                            itemId = vid,
                            name = ThaiItemNames.Resolve(vid, vr["ItemName"]?.ToString()),
                            attack = I(vr["attack"]),
                            defence = I(vr["defence"]),
                            addStr = I(vr["add_Str"]),
                            addDex = I(vr["add_Dex"]),
                            addInt = I(vr["add_INT"]),
                            addEsp = I(vr["add_esp"]),
                            addSpt = I(vr["add_spt"]),
                            incHp = I(vr["inc_HP"]),
                            incSta = I(vr["inc_Sta"]),
                            incSp = I(vr["inc_Sp"]),
                            addAp = I(vr["bAddAp"]),
                            addDp = I(vr["bAddDp"]),
                            addMartial = I(vr["bAddMartial"]),
                            addBrandish = I(vr["bAddBrandish"])
                        };
                    }
                }

                for (int st = 1; st <= 7; st++)
                {
                    var variants = new List<object>();
                    foreach (var vid in stageIds[st])
                    {
                        if (variantMap.TryGetValue(vid, out var obj)) variants.Add(obj);
                    }
                    if (variants.Count > 0)
                    {
                        upgradeStages.Add(new { stage = st, variants });
                    }
                }
            }
        }
        catch (SqlException ex) when (ex.Number is 208 or 229) { }

        return new
        {
            item = new
            {
                itemId = I(r["ItemID"]),
                name = ThaiItemNames.Resolve(I(r["ItemID"]), r["ItemName"]?.ToString()),
                catag = I(r["catag"]),
                itemPart = I(r["item_part"]),
                buyPrice = Convert.ToInt64(Math.Round(Convert.ToDouble(r["Buy_Price"] ?? 0))),
                attack = I(r["attack"]),
                defence = I(r["defence"]),
                durability = I(r["durability"]),
                stamina = I(r["stamina"]),
                sp = I(r["SP"]),
                hp = I(r["HP"]),
                maxCount = Math.Max(1, I(r["maxcount"])),
                repair = I(r["repair"]),
                addStr = I(r["add_Str"]),
                addDex = I(r["add_Dex"]),
                addInt = I(r["add_INT"]),
                addEsp = I(r["add_esp"]),
                addSpt = I(r["add_spt"]),
                addChakra = I(r["add_chakra"]),
                addPrana = I(r["add_prana"]),
                incHp = I(r["inc_HP"]),
                incSta = I(r["inc_Sta"]),
                incSp = I(r["inc_Sp"]),
                addMartial = I(r["bAddMartial"]),
                addBrandish = I(r["bAddBrandish"]),
                addDodge = I(r["bAddDodge"]),
                addTactic = I(r["bAddTactic"]),
                addAp = I(r["bAddAp"]),
                addDp = I(r["bAddDp"]),
                addHitPer = I(r["bAddHitPer"]),
                addDefPer = I(r["bAddDefPer"]),
                addApPer = I(r["bAddApPer"]),
                attSpeed = I(r["bAttSpeed"]),
                run = I(r["bRun"]),
                needStr = I(r["need_str"]),
                needDex = I(r["need_dex"]),
                needEsp = I(r["need_esp"]),
                needSpt = I(r["need_spt"]),
                needInt = I(r["need_int"]),
                needMat = I(r["need_mat"]),
                needBra = I(r["need_bra"]),
                needChakra = I(r["need_chakra"]),
                needPrana = I(r["need_prana"]),
                upgradeFlag = I(r["upgrade_flag"]),
                heroFlag = I(r["hero_flag"])
            },
            droppedBy,
            stores,
            upgradeTable = new
            {
                probs = upgradeProbs,
                stages = upgradeStages
            }
        };
    }

    public async Task<object> GetDatabaseInfo(PatchStorage patches)
    {
        int pointsPerBaht = 10;
        int onlinePointsPerPulse = 5;
        int onlinePulseMinutes = 15;
        int dailyCheckinOnlinePoints = 20;
        string discordUrl = "";
        try
        {
            var sr = await Query($"SELECT TOP 1 PointsPerBaht, OnlinePointsPerPulse, OnlinePulseMinutes, DailyCheckinOnlinePoints, DiscordUrl FROM {W}ShopSettings WHERE Id=1");
            if (sr.Count == 1)
            {
                pointsPerBaht = Math.Max(1, Convert.ToInt32(sr[0]["PointsPerBaht"] ?? 10));
                onlinePointsPerPulse = Math.Max(1, Convert.ToInt32(sr[0]["OnlinePointsPerPulse"] ?? 5));
                onlinePulseMinutes = Math.Max(1, Convert.ToInt32(sr[0]["OnlinePulseMinutes"] ?? 15));
                dailyCheckinOnlinePoints = Math.Max(0, Convert.ToInt32(sr[0]["DailyCheckinOnlinePoints"] ?? 20));
                discordUrl = (sr[0]["DiscordUrl"]?.ToString() ?? "").Trim();
            }
        }
        catch { }

        string patchVersion = "0";
        int fileCount = 0;
        long totalBytes = 0;
        try
        {
            if (File.Exists(patches.ManifestPath))
            {
                using var doc = JsonDocument.Parse(await File.ReadAllTextAsync(patches.ManifestPath));
                var root = doc.RootElement;
                if (root.TryGetProperty("version", out var vEl) && vEl.ValueKind == JsonValueKind.String)
                    patchVersion = vEl.GetString() ?? "0";
                if (root.TryGetProperty("files", out var filesEl) && filesEl.ValueKind == JsonValueKind.Array)
                {
                    fileCount = filesEl.GetArrayLength();
                    foreach (var f in filesEl.EnumerateArray())
                    {
                        if (f.TryGetProperty("size", out var szEl) && szEl.ValueKind == JsonValueKind.Number)
                            totalBytes += szEl.GetInt64();
                    }
                }
            }
        }
        catch { }

        var changelog = new[]
        {
            new
            {
                version = "v3.0.0",
                date = "2026-12-23",
                title = "อัปเดตใหญ่ Phase 1 + Phase 2 — Modern UI, Craft, Mission, VIP & Office",
                items = new[]
                {
                    "เพิ่มสกุลเงินที่ 3 Event Point (EP) สำหรับกิจกรรม ภารกิจ และร้านค้าพิเศษ",
                    "ระบบ Craft System (คราฟต์ไอเทมในเกมและ /member) รองรับสูตร 5 หมวดและโอกาสติด/ไม่เสียวัตถุดิบ",
                    "ระบบ Daily / Weekly Mission (ออนไลน์, เช็คอินต่อเนื่อง, ล่าบอสจาก BossKill) รับ EP และของรางวัล",
                    "ระบบ VIP Membership ราย 7/30 วัน (แต้มออนไลน์ x2, โบนัสเช็คอิน, ส่วนลดเว็บมอลล์, ป้าย [VIP] บน Ranking)",
                    "ระบบ OFFICE ดูคลังส่วนตัวระยะไกลแบบอ่านอย่างเดียว และ RECOVER ITEM ขอคืนไอเทมให้ GM อนุมัติใน 1 คลิก",
                    "หน้าต่างตั้งค่าเกม NDSettings ใน Launcher, Discord Rich Presence, ลดแลค Effect/ล็อกมุมกล้อง และ HUD มุมขวาบน",
                    "ตารางคำนวณอัปเกรด +1 ถึง +9 ในหน้าข้อมูลไอเทม และหน้าข้อมูลเซิร์ฟเวอร์ /database/info"
                }
            },
            new
            {
                version = "v2.7.0",
                date = "2026-12-18",
                title = "Retro QoL Pack — แต้มออนไลน์ เช็คอินรายวัน โค้ดรางวัล และตารางบอส",
                items = new[]
                {
                    "เพิ่มแต้มออนไลน์ (OP) จากการอยู่ในเกม, เช็คอินรายวัน, ระบบ Redeem Code และรางวัลอัปเลเวล",
                    "เปิดใช้งานร้านค้าในเกม (F10) พร้อมส่งของเข้าตัวละครทันทีเมื่อออนไลน์ผ่าน Item_to_Game"
                }
            },
            new
            {
                version = "v2.6.0",
                date = "2026-12-16",
                title = "Wiki & Database Portal และ Auto-Patch Launcher",
                items = new[]
                {
                    "เปิดพอร์ทัล Wiki แผนที่ มอนสเตอร์ อัตราดรอป ไอเทม Ranking และ Boss Log แบบเรียลไทม์",
                    "เพิ่มระบบ Auto-Patch ตรวจสอบ SHA-256 ผ่าน TLS Cert Pinning ใน Nage9-Launcher.exe"
                }
            },
            new
            {
                version = "v2.5.0",
                date = "2026-12-10",
                title = "Member Portal & PromptPay QR",
                items = new[]
                {
                    "เปิดระบบสมาชิก /member เติมเงินพร้อมเพย์อัตโนมัติ (TMWeasy) แนบสลิป และโปรโมชั่นเติมสะสม"
                }
            }
        };

        return new
        {
            serverName = "N-Station • N-age 9.0",
            version = "v3.0.0",
            pointsPerBaht,
            onlinePointsPerPulse,
            onlinePulseMinutes,
            dailyCheckinOnlinePoints,
            discordUrl,
            patch = new
            {
                patchVersion,
                fileCount,
                totalBytes
            },
            changelog
        };
    }

    public async Task<object> GetDatabaseRanking(string? cls)
    {
        int? classCode = (cls ?? "all").Trim().ToLowerInvariant() switch
        {
            "martial" => 0,
            "brandish" => 2,
            "chakra" => 6,
            "prana" => 7,
            _ => null
        };
        string filter = classCode.HasValue ? "AND c.baseskill = @cls" : "";
        string filterSimple = classCode.HasValue ? "AND baseskill = @cls" : "";
        List<Dictionary<string, object?>> rows;
        bool hasFlv = true;
        bool hasVipCol = true;
        try
        {
            rows = await Query(
                $"SELECT TOP 50 c.charPropID, RTRIM(c.charName) AS charName, c.Lv, c.Exp, c.baseskill, c.flv, c.glogin, c.glogout, " +
                $"CASE WHEN w.VipExpiresUtc IS NOT NULL AND w.VipExpiresUtc > GETUTCDATE() THEN 1 ELSE 0 END AS isVip " +
                $"FROM {G}CharInfo c " +
                $"OUTER APPLY (SELECT TOP 1 m.propid FROM {M}charname_1 m WITH (NOLOCK) WHERE m.charpropid = c.charPropID ORDER BY m.propid) cm " +
                $"LEFT JOIN {W}PlayerWallets w ON w.MemberPropId = cm.propid " +
                $"WHERE c.used=1 {filter} ORDER BY c.Lv DESC, c.Exp DESC, c.charPropID ASC",
                P("@cls", classCode ?? -1, SqlDbType.Int));
        }
        catch (SqlException)
        {
            hasVipCol = false;
            try
            {
                rows = await Query(
                    $"SELECT TOP 50 charPropID, RTRIM(charName) AS charName, Lv, Exp, baseskill, flv, glogin, glogout, 0 AS isVip " +
                    $"FROM {G}CharInfo WHERE used=1 {filterSimple} ORDER BY Lv DESC, Exp DESC, charPropID ASC",
                    P("@cls", classCode ?? -1, SqlDbType.Int));
            }
            catch (SqlException ex) when (ex.Number is 207 or 230)
            {
                hasFlv = false;
                rows = await Query(
                    $"SELECT TOP 50 charPropID, RTRIM(charName) AS charName, Lv, Exp, baseskill, glogin, glogout, 0 AS isVip " +
                    $"FROM {G}CharInfo WHERE used=1 {filterSimple} ORDER BY Lv DESC, Exp DESC, charPropID ASC",
                    P("@cls", classCode ?? -1, SqlDbType.Int));
            }
        }

        int rank = 1;
        var players = rows.Select(r =>
        {
            int bs = Convert.ToInt32(r["baseskill"] ?? 0);
            DateTime? li = r["glogin"] as DateTime?;
            DateTime? lo = r["glogout"] as DateTime?;
            bool online = li.HasValue && (!lo.HasValue || li.Value > lo.Value);
            return new
            {
                rank = rank++,
                charPropId = Convert.ToInt32(r["charPropID"]),
                charName = (r["charName"]?.ToString() ?? "").Trim(),
                level = Convert.ToInt32(r["Lv"] ?? 1),
                exp = Convert.ToInt64(r["Exp"] ?? 0),
                classCode = bs,
                className = BaseSkillLabels.TryGetValue(bs, out var cl) ? cl : $"Class {bs}",
                fame = hasFlv ? Convert.ToInt32(r["flv"] ?? 0) : 0,
                online,
                isVip = hasVipCol && Convert.ToInt32(r["isVip"] ?? 0) == 1
            };
        }).ToList();

        return new { cls = (cls ?? "all").ToLowerInvariant(), players };
    }

    public async Task<object> GetDatabaseBossLog()
    {
        var schedules = await GetPublicBossSchedules();
        var recentKills = new List<object>();
        try
        {
            var rows = await Query(
                $"SELECT TOP 50 bk.ki, RTRIM(bk.charName) AS charName, bk.kill_npcPropID, n.k_name, n.e_name, bk.kill_map, RTRIM(m.mapname) AS mapname, bk.kill_Time " +
                $"FROM {G}BossKill bk " +
                $"LEFT JOIN {G}npcinfo n ON n.propid = bk.kill_npcPropID " +
                $"LEFT JOIN {G}mapprop m ON m.mid = bk.kill_map " +
                $"ORDER BY bk.kill_Time DESC, bk.ki DESC");
            foreach (var r in rows)
            {
                int pid = Convert.ToInt32(r["kill_npcPropID"] ?? 0);
                recentKills.Add(new
                {
                    killId = Convert.ToInt32(r["ki"] ?? 0),
                    charName = (r["charName"]?.ToString() ?? "").Trim(),
                    bossPropId = pid,
                    bossName = FormatNpcName(r["e_name"], r["k_name"], pid),
                    mapId = Convert.ToInt32(r["kill_map"] ?? 0),
                    mapName = (r["mapname"]?.ToString() ?? "").Trim(),
                    killTime = r["kill_Time"]
                });
            }
        }
        catch (SqlException ex) when (ex.Number is 208 or 229) { }
        return new { bosses = schedules, recentKills };
    }
}
