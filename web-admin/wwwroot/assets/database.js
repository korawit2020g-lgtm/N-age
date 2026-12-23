(() => {
  const $ = (s) => document.querySelector(s);
  const $$ = (s) => Array.from(document.querySelectorAll(s));
  const fmt = (n) => Number(n || 0).toLocaleString('th-TH');
  const fmtDate = (iso) => iso ? new Date(iso).toLocaleString('th-TH') : '-';

  let bossTickTimer = null;
  let bossRows = [];

  function el(tag, cls, text) {
    const n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text !== undefined && text !== null) n.textContent = String(text);
    return n;
  }

  function makeIcon(itemId, large = false) {
    const box = el('div', large ? 'db-item-icon-lg' : 'db-item-icon');
    if (Number(itemId) > 0) {
      const img = document.createElement('img');
      img.src = `/api/item-icon/${Number(itemId)}`;
      img.alt = `#${itemId}`;
      img.loading = 'lazy';
      img.addEventListener('error', () => { img.remove(); box.textContent = '?'; });
      box.appendChild(img);
    } else {
      box.textContent = '?';
    }
    return box;
  }

  async function api(url) {
    const r = await fetch(url, { credentials: 'same-origin' });
    const d = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(d.error || `โหลดข้อมูลไม่สำเร็จ (${r.status})`);
    return d;
  }

  function clearBossTimer() {
    if (bossTickTimer) { clearInterval(bossTickTimer); bossTickTimer = null; }
  }

  function navigate(path, replace = false) {
    if (replace) history.replaceState(null, '', path);
    else if (location.pathname !== path) history.pushState(null, '', path);
    route();
  }

  function setActiveNav(key) {
    $$('.db-nav-link').forEach((a) => a.classList.toggle('active', a.dataset.key === key));
  }

  function formatCountdown(sec) {
    if (sec < 0) return '--:--:--';
    const s = Math.max(0, Math.floor(sec));
    const h = String(Math.floor(s / 3600)).padStart(2, '0');
    const m = String(Math.floor((s % 3600) / 60)).padStart(2, '0');
    const r = String(s % 60).padStart(2, '0');
    return `${h}:${m}:${r}`;
  }

  function buildHeading(title, crumbLinks = []) {
    const frag = document.createDocumentFragment();
    if (crumbLinks.length) {
      const cr = el('div', 'db-crumb');
      crumbLinks.forEach((c, idx) => {
        if (idx > 0) cr.appendChild(document.createTextNode(' / '));
        if (c.href) {
          const a = el('a', '', c.label);
          a.href = c.href;
          a.addEventListener('click', (e) => { e.preventDefault(); navigate(c.href); });
          cr.appendChild(a);
        } else {
          cr.appendChild(el('span', '', c.label));
        }
      });
      frag.appendChild(cr);
    }
    const bar = el('div', 'db-heading-bar');
    bar.appendChild(el('h1', '', title));
    frag.appendChild(bar);
    return frag;
  }

  function makePager(page, totalPages, onPage) {
    const p = el('div', 'db-pager');
    const prev = el('button', 'db-btn-sec', '« ก่อนหน้า');
    prev.type = 'button';
    prev.disabled = page <= 1;
    prev.addEventListener('click', () => onPage(page - 1));
    const next = el('button', 'db-btn-sec', 'ถัดไป »');
    next.type = 'button';
    next.disabled = page >= totalPages;
    next.addEventListener('click', () => onPage(page + 1));
    p.append(prev, el('span', '', `หน้า ${page} / ${Math.max(1, totalPages)}`), next);
    return p;
  }

  async function loadSummary() {
    try {
      const s = await api('/api/database/summary');
      $('#sum-maps').textContent = fmt(s.mapsCount);
      $('#sum-monsters').textContent = fmt(s.monstersCount);
      $('#sum-items').textContent = fmt(s.itemsCount);
      $('#sum-bosses').textContent = fmt(s.bossesCount);
      const disc = $('#db-discord-link');
      if (s.discordUrl && /^https:\/\//i.test(s.discordUrl)) {
        disc.href = s.discordUrl;
        disc.hidden = false;
      } else {
        disc.hidden = true;
      }
      return s;
    } catch { return null; }
  }

  async function renderHome(view) {
    setActiveNav('map');
    const s = await api('/api/database/summary');
    view.replaceChildren();
    view.appendChild(buildHeading('N-Age 9.0 Game Database & Wiki'));

    const grid = el('div', 'db-kpi-grid');
    [
      ['แผนที่ทั้งหมด', fmt(s.mapsCount), '/database/map'],
      ['มอนสเตอร์ & บอส', fmt(s.monstersCount), '/database/monster'],
      ['ไอเทมในเกม', fmt(s.itemsCount), '/database/items'],
      ['ตัวละครในเซิร์ฟ', fmt(s.playersCount), '/ranking']
    ].forEach(([lbl, val, href]) => {
      const k = el('div', 'db-kpi');
      k.append(el('span', '', lbl), el('strong', '', val));
      k.addEventListener('click', () => navigate(href));
      grid.appendChild(k);
    });
    view.appendChild(grid);

    const card = el('div', 'db-card');
    card.appendChild(el('h2', '', 'เริ่มต้นค้นหาข้อมูลเกม'));
    const bar = el('div', 'db-toolbar');
    const mBtn = el('button', 'db-btn', 'ดูแผนที่ทั้งหมด');
    mBtn.addEventListener('click', () => navigate('/database/map'));
    const mobBtn = el('button', 'db-btn-sec', 'ค้นหามอนสเตอร์ / ดรอป');
    mobBtn.addEventListener('click', () => navigate('/database/monster'));
    const itBtn = el('button', 'db-btn-sec', 'ค้นหาไอเทม');
    itBtn.addEventListener('click', () => navigate('/database/items'));
    const rkBtn = el('button', 'db-btn-sec', 'อันดับผู้เล่น (Ranking)');
    rkBtn.addEventListener('click', () => navigate('/ranking'));
    const bsBtn = el('button', 'db-btn-sec', 'ตารางบอส & Boss Log');
    bsBtn.addEventListener('click', () => navigate('/database/boss'));
    const infoBtn = el('button', 'db-btn-sec', 'ข้อมูลเซิร์ฟ / Patch Notes');
    infoBtn.addEventListener('click', () => navigate('/database/info'));
    bar.append(mBtn, mobBtn, itBtn, rkBtn, bsBtn, infoBtn);
    card.appendChild(bar);
    view.appendChild(card);
  }

  async function renderMapList(view) {
    setActiveNav('map');
    view.replaceChildren();
    view.appendChild(buildHeading('รายชื่อแผนที่ทั้งหมด (Maps)', [{ label: 'Wiki', href: '/database' }, { label: 'แผนที่' }]));

    const toolbar = el('div', 'db-toolbar');
    const inp = el('input', 'db-input');
    inp.placeholder = 'ค้นหาชื่อแผนที่หรือเลข Map ID...';
    const btn = el('button', 'db-btn', 'ค้นหา');
    btn.type = 'button';
    toolbar.append(inp, btn);
    view.appendChild(toolbar);

    const wrap = el('div', 'db-table-wrap');
    const table = el('table', 'db-table');
    const thead = el('thead');
    const hr = el('tr');
    ['Map ID', 'ชื่อแผนที่', 'ชนิดมอนสเตอร์', 'โซนเกิด', 'จำนวนมอนสเตอร์รวม'].forEach((h, i) => {
      const th = el('th', i >= 2 ? 'db-num' : '', h);
      hr.appendChild(th);
    });
    thead.appendChild(hr);
    const tbody = el('tbody');
    table.append(thead, tbody);
    wrap.appendChild(table);
    view.appendChild(wrap);

    async function load() {
      const d = await api('/api/database/maps?q=' + encodeURIComponent(inp.value.trim()));
      tbody.replaceChildren();
      if (!d.maps.length) {
        const tr = el('tr');
        const td = el('td', 'db-center', 'ไม่พบแผนที่ที่ค้นหา');
        td.colSpan = 5;
        tr.appendChild(td);
        tbody.appendChild(tr);
        return;
      }
      d.maps.forEach((m) => {
        const tr = el('tr', 'db-row-link');
        tr.addEventListener('click', () => navigate(`/database/map/info/${m.mid}`));
        tr.appendChild(el('td', '', `#${m.mid}`));
        const tdName = el('td');
        const a = el('a', '', m.mapName || `Map ${m.mid}`);
        a.href = `/database/map/info/${m.mid}`;
        a.addEventListener('click', (e) => { e.preventDefault(); e.stopPropagation(); navigate(`/database/map/info/${m.mid}`); });
        tdName.appendChild(a);
        tr.appendChild(tdName);
        tr.appendChild(el('td', 'db-num', fmt(m.monsterSpecies)));
        tr.appendChild(el('td', 'db-num', fmt(m.spawnZones)));
        tr.appendChild(el('td', 'db-num', fmt(m.totalSpawns)));
        tbody.appendChild(tr);
      });
    }
    btn.addEventListener('click', load);
    inp.addEventListener('keydown', (e) => { if (e.key === 'Enter') load(); });
    await load();
  }

  function drawSpawnRadar(canvas, zones, onHoverPropId) {
    const ctx = canvas.getContext('2d');
    const W = canvas.width = canvas.clientWidth || 400;
    const H = canvas.height = 300;
    ctx.fillStyle = '#0c1724';
    ctx.fillRect(0, 0, W, H);

    // Grid lines
    ctx.strokeStyle = 'rgba(255,255,255,0.06)';
    ctx.lineWidth = 1;
    for (let x = 0; x < W; x += 32) { ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, H); ctx.stroke(); }
    for (let y = 0; y < H; y += 32) { ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(W, y); ctx.stroke(); }

    if (!zones || !zones.length) {
      ctx.fillStyle = '#9aa3b2';
      ctx.font = '13px sans-serif';
      ctx.textAlign = 'center';
      ctx.fillText('ไม่มีข้อมูลจุดเกิดมอนสเตอร์ในแผนที่นี้', W / 2, H / 2);
      return;
    }

    let minX = Infinity, maxX = -Infinity, minZ = Infinity, maxZ = -Infinity;
    zones.forEach((z) => {
      minX = Math.min(minX, z.minX, z.cx);
      maxX = Math.max(maxX, z.maxX, z.cx);
      minZ = Math.min(minZ, z.minZ, z.cz);
      maxZ = Math.max(maxZ, z.maxZ, z.cz);
    });
    const spanX = Math.max(10, maxX - minX);
    const spanZ = Math.max(10, maxZ - minZ);
    const pad = 20;
    const toX = (x) => pad + ((x - minX) / spanX) * (W - pad * 2);
    const toY = (z) => H - pad - ((z - minZ) / spanZ) * (H - pad * 2);

    const rendered = [];
    zones.forEach((z) => {
      const x1 = toX(Math.min(z.minX, z.maxX));
      const x2 = toX(Math.max(z.minX, z.maxX));
      const y1 = toY(Math.max(z.minZ, z.maxZ));
      const y2 = toY(Math.min(z.minZ, z.maxZ));
      ctx.fillStyle = 'rgba(201, 111, 40, 0.22)';
      ctx.strokeStyle = 'rgba(240, 145, 65, 0.65)';
      ctx.lineWidth = 1;
      const rw = Math.max(4, x2 - x1);
      const rh = Math.max(4, y2 - y1);
      ctx.fillRect(x1, y1, rw, rh);
      ctx.strokeRect(x1, y1, rw, rh);

      const cx = toX(z.cx);
      const cy = toY(z.cz);
      ctx.fillStyle = '#e5534b';
      ctx.beginPath();
      ctx.arc(cx, cy, 3.5, 0, Math.PI * 2);
      ctx.fill();
      rendered.push({ cx, cy, z });
    });

    canvas.onmousemove = (e) => {
      const rect = canvas.getBoundingClientRect();
      const mx = e.clientX - rect.left;
      const my = e.clientY - rect.top;
      let best = null, bestD = 18;
      for (const r of rendered) {
        const d = Math.hypot(mx - r.cx, my - r.cy);
        if (d < bestD) { bestD = d; best = r.z; }
      }
      if (best && best.spawns.length) {
        canvas.title = `จุด #${best.posIndex} (${best.cx}, ${best.cz}): ` + best.spawns.map((s) => `${s.name} x${s.count}`).join(', ');
        onHoverPropId(best.spawns[0].propId);
      } else {
        canvas.title = '';
        onHoverPropId(null);
      }
    };
  }

  async function renderMapInfo(view, mid) {
    setActiveNav('map');
    const d = await api(`/api/database/maps/${mid}`);
    view.replaceChildren();
    view.appendChild(buildHeading(`Map ${d.map.mapName} — Info`, [
      { label: 'Wiki', href: '/database' },
      { label: 'แผนที่', href: '/database/map' },
      { label: `${d.map.mapName} (#${d.map.mid})` }
    ]));

    const topGrid = el('div', 'db-map-radar-wrap');
    const radarBox = el('div', 'db-radar-box');
    const canvas = el('canvas', 'db-radar-canvas');
    const legend = el('div', 'db-radar-legend');
    legend.append(el('span', '', 'จุดแดง = ตำแหน่งเกิดมอนสเตอร์ (NpcPos)'), el('span', '', `${d.zones.length} โซน`));
    radarBox.append(canvas, legend);

    const infoCard = el('div', 'db-card');
    infoCard.appendChild(el('h2', '', `รายละเอียดแผนที่ ${d.map.mapName}`));
    const sg = el('div', 'db-stats-grid');
    [
      ['Map ID', `#${d.map.mid}`],
      ['City ID', String(d.map.city)],
      ['ขนาด (X, Z)', `${d.map.px} × ${d.map.pz}`],
      ['ชนิดมอนสเตอร์', fmt(d.monsters.length)],
      ['โซนเกิดทั้งหมด', fmt(d.zones.length)],
      ['มอนสเตอร์รวม', fmt(d.monsters.reduce((a, b) => a + b.spawnCount, 0))]
    ].forEach(([l, v]) => {
      const t = el('div', 'db-stat-tile');
      t.append(el('span', '', l), el('strong', '', v));
      sg.appendChild(t);
    });
    infoCard.appendChild(sg);
    topGrid.append(radarBox, infoCard);
    view.appendChild(topGrid);

    const wrap = el('div', 'db-table-wrap');
    const table = el('table', 'db-table');
    const thead = el('thead');
    const hr = el('tr');
    ['Name', 'Level', 'AP', 'DP', 'HP', 'EXP', 'Respawn Time', 'จำนวนเกิด'].forEach((h, i) => {
      hr.appendChild(el('th', i >= 1 && i !== 6 ? 'db-num' : '', h));
    });
    thead.appendChild(hr);
    const tbody = el('tbody');
    const rowMap = new Map();
    d.monsters.forEach((m) => {
      const tr = el('tr', 'db-row-link');
      tr.addEventListener('click', () => navigate(`/database/monster/info/${m.propId}`));
      const tdName = el('td');
      const a = el('a', '', m.name);
      a.href = `/database/monster/info/${m.propId}`;
      a.addEventListener('click', (e) => { e.preventDefault(); e.stopPropagation(); navigate(`/database/monster/info/${m.propId}`); });
      tdName.appendChild(a);
      if (m.isBoss) {
        tdName.appendChild(document.createTextNode(' '));
        tdName.appendChild(el('span', 'db-badge db-badge-boss', 'BOSS'));
      }
      tr.appendChild(tdName);
      tr.appendChild(el('td', 'db-num', fmt(m.level)));
      tr.appendChild(el('td', 'db-num', fmt(m.ap)));
      tr.appendChild(el('td', 'db-num', fmt(m.dp)));
      tr.appendChild(el('td', 'db-num', fmt(m.hp)));
      tr.appendChild(el('td', 'db-num', fmt(m.exp)));
      tr.appendChild(el('td', '', m.respawnText));
      tr.appendChild(el('td', 'db-num', `${fmt(m.spawnCount)} (${m.zoneCount} โซน)`));
      tbody.appendChild(tr);
      rowMap.set(m.propId, tr);
    });
    if (!d.monsters.length) {
      const tr = el('tr');
      const td = el('td', 'db-center', 'ไม่มีข้อมูลมอนสเตอร์ในแผนที่นี้');
      td.colSpan = 8;
      tr.appendChild(td);
      tbody.appendChild(tr);
    }
    table.append(thead, tbody);
    wrap.appendChild(table);
    view.appendChild(wrap);

    requestAnimationFrame(() => drawSpawnRadar(canvas, d.zones, (pid) => {
      rowMap.forEach((tr, id) => tr.classList.toggle('db-row-highlight', id === pid));
    }));
  }

  async function renderMonsterList(view) {
    setActiveNav('monster');
    view.replaceChildren();
    view.appendChild(buildHeading('รายชื่อมอนสเตอร์ทั้งหมด (Monsters)', [{ label: 'Wiki', href: '/database' }, { label: 'มอนสเตอร์' }]));

    const toolbar = el('div', 'db-toolbar');
    const inp = el('input', 'db-input');
    inp.placeholder = 'ค้นหาชื่อมอนสเตอร์ หรือ PropID...';
    const bossChkLbl = el('label', 'db-btn-sec');
    const bossChk = document.createElement('input');
    bossChk.type = 'checkbox';
    bossChkLbl.append(bossChk, document.createTextNode(' เฉพาะบอส (BossQuest)'));
    const btn = el('button', 'db-btn', 'ค้นหา');
    toolbar.append(inp, bossChkLbl, btn);
    view.appendChild(toolbar);

    const wrap = el('div', 'db-table-wrap');
    const table = el('table', 'db-table');
    const thead = el('thead');
    const hr = el('tr');
    ['ID', 'Name', 'Level', 'AP', 'DP', 'HP', 'EXP', 'Respawn'].forEach((h, i) => {
      hr.appendChild(el('th', i >= 2 && i !== 7 ? 'db-num' : '', h));
    });
    thead.appendChild(hr);
    const tbody = el('tbody');
    table.append(thead, tbody);
    wrap.appendChild(table);
    const pagerHost = el('div');
    view.append(wrap, pagerHost);

    let page = 1;
    async function load() {
      const qs = new URLSearchParams({ q: inp.value.trim(), page: String(page), pageSize: '25', boss: bossChk.checked ? 'true' : 'false' });
      const d = await api('/api/database/monsters?' + qs.toString());
      tbody.replaceChildren();
      d.monsters.forEach((m) => {
        const tr = el('tr', 'db-row-link');
        tr.addEventListener('click', () => navigate(`/database/monster/info/${m.propId}`));
        tr.appendChild(el('td', '', `#${m.propId}`));
        const tdN = el('td');
        const a = el('a', '', m.name);
        a.href = `/database/monster/info/${m.propId}`;
        a.addEventListener('click', (e) => { e.preventDefault(); e.stopPropagation(); navigate(`/database/monster/info/${m.propId}`); });
        tdN.appendChild(a);
        if (m.isBoss) { tdN.appendChild(document.createTextNode(' ')); tdN.appendChild(el('span', 'db-badge db-badge-boss', 'BOSS')); }
        tr.append(tdN, el('td', 'db-num', fmt(m.level)), el('td', 'db-num', fmt(m.ap)), el('td', 'db-num', fmt(m.dp)), el('td', 'db-num', fmt(m.hp)), el('td', 'db-num', fmt(m.exp)), el('td', '', m.respawnText));
        tbody.appendChild(tr);
      });
      if (!d.monsters.length) {
        const tr = el('tr');
        const td = el('td', 'db-center', 'ไม่พบมอนสเตอร์ที่ค้นหา');
        td.colSpan = 8;
        tr.appendChild(td);
        tbody.appendChild(tr);
      }
      pagerHost.replaceChildren(makePager(d.page, d.totalPages, (np) => { page = np; load(); }));
    }
    btn.addEventListener('click', () => { page = 1; load(); });
    bossChk.addEventListener('change', () => { page = 1; load(); });
    inp.addEventListener('keydown', (e) => { if (e.key === 'Enter') { page = 1; load(); } });
    await load();
  }

  async function renderMonsterInfo(view, propId) {
    setActiveNav('monster');
    const d = await api(`/api/database/monsters/${propId}`);
    const m = d.monster;
    view.replaceChildren();
    view.appendChild(buildHeading(m.name, [
      { label: 'Wiki', href: '/database' },
      { label: 'มอนสเตอร์', href: '/database/monster' },
      { label: `${m.name} (#${m.propId})` }
    ]));

    const statCard = el('div', 'db-card');
    const head = el('div', 'db-detail-head');
    head.appendChild(el('h2', '', `${m.name} (Lv.${m.level})`));
    if (m.isBoss) head.appendChild(el('span', 'db-badge db-badge-boss', 'BOSS'));
    statCard.appendChild(head);
    const sg = el('div', 'db-stats-grid');
    [
      ['HP', fmt(m.hp)], ['AP', fmt(m.ap)], ['DP', fmt(m.dp)], ['EXP', fmt(m.exp)],
      ['Respawn', m.respawnText], ['Critical', `${m.critical}%`],
      ['STR / DEX', `${m.str} / ${m.dex}`], ['ESP / SPT / INT', `${m.esp} / ${m.spt} / ${m.intel}`]
    ].forEach(([l, v]) => {
      const t = el('div', 'db-stat-tile');
      t.append(el('span', '', l), el('strong', '', v));
      sg.appendChild(t);
    });
    statCard.appendChild(sg);
    view.appendChild(statCard);

    // Drop List
    const dropCard = el('div', 'db-card');
    dropCard.appendChild(el('h2', '', `รายการดรอปปกติ (Drop Group #${m.normDrop})`));
    const dw = el('div', 'db-table-wrap');
    const dt = el('table', 'db-table');
    const dh = el('thead');
    const dhr = el('tr');
    ['Icon', 'Item', 'อัตราดรอป (Prob)', 'หมายเหตุ'].forEach((h, i) => dhr.appendChild(el('th', i === 2 ? 'db-num' : '', h)));
    dh.appendChild(dhr);
    const db = el('tbody');
    d.drops.forEach((dr) => {
      const tr = el('tr');
      const tdIc = el('td');
      tdIc.appendChild(makeIcon(dr.isMoney ? 0 : dr.itemId));
      const tdNm = el('td');
      if (dr.isMoney) {
        tdNm.textContent = `${dr.itemName} (${fmt(dr.minMoney)}–${fmt(dr.maxMoney)})`;
      } else {
        const a = el('a', '', dr.itemName);
        a.href = `/database/item/info/${dr.itemId}`;
        a.addEventListener('click', (e) => { e.preventDefault(); navigate(`/database/item/info/${dr.itemId}`); });
        tdNm.appendChild(a);
        tr.classList.add('db-row-link');
        tr.addEventListener('click', () => navigate(`/database/item/info/${dr.itemId}`));
      }
      const tdPr = el('td', 'db-num');
      tdPr.appendChild(el('span', 'db-badge db-badge-prob', `${Number(dr.probPercent).toFixed(3)}%`));
      tr.append(tdIc, tdNm, tdPr, el('td', '', dr.isMoney ? 'เงิน' : `#${dr.itemId}`));
      db.appendChild(tr);
    });
    if (!d.drops.length) {
      const tr = el('tr');
      const td = el('td', 'db-center', 'ไม่มีข้อมูลการดรอปสำหรับมอนสเตอร์นี้');
      td.colSpan = 4;
      tr.appendChild(td);
      db.appendChild(tr);
    }
    dt.append(dh, db);
    dw.appendChild(dt);
    dropCard.appendChild(dw);
    view.appendChild(dropCard);

    if (d.bossDrops && d.bossDrops.length) {
      const bdCard = el('div', 'db-card');
      bdCard.appendChild(el('h2', '', `รายการดรอปพิเศษบอส (BossDrop #${m.specDrop})`));
      const bdw = el('div', 'db-table-wrap');
      const bdt = el('table', 'db-table');
      const bdh = el('thead');
      const bdhr = el('tr');
      ['Icon', 'Item', 'Max Term'].forEach((h) => bdhr.appendChild(el('th', '', h)));
      bdh.appendChild(bdhr);
      const bdb = el('tbody');
      d.bossDrops.forEach((dr) => {
        const tr = el('tr');
        const tdIc = el('td');
        tdIc.appendChild(makeIcon(dr.isMoney ? 0 : dr.itemId));
        const tdNm = el('td');
        if (dr.isMoney) tdNm.textContent = `${dr.itemName} (${fmt(dr.minMoney)}–${fmt(dr.maxMoney)})`;
        else {
          const a = el('a', '', dr.itemName);
          a.href = `/database/item/info/${dr.itemId}`;
          a.addEventListener('click', (e) => { e.preventDefault(); navigate(`/database/item/info/${dr.itemId}`); });
          tdNm.appendChild(a);
        }
        tr.append(tdIc, tdNm, el('td', '', String(dr.maxTerm)));
        bdb.appendChild(tr);
      });
      bdt.append(bdh, bdb);
      bdw.appendChild(bdt);
      bdCard.appendChild(bdw);
      view.appendChild(bdCard);
    }

    // Spawn Locations
    const spCard = el('div', 'db-card');
    spCard.appendChild(el('h2', '', 'แผนที่ที่พบ (Spawn Locations)'));
    const sw = el('div', 'db-table-wrap');
    const st = el('table', 'db-table');
    const sh = el('thead');
    const shr = el('tr');
    ['แผนที่', 'จำนวนโซน', 'จำนวนเกิดรวม'].forEach((h, i) => shr.appendChild(el('th', i > 0 ? 'db-num' : '', h)));
    sh.appendChild(shr);
    const sb = el('tbody');
    d.spawnMaps.forEach((s) => {
      const tr = el('tr', 'db-row-link');
      tr.addEventListener('click', () => navigate(`/database/map/info/${s.mid}`));
      const td = el('td');
      const a = el('a', '', `${s.mapName} (#${s.mid})`);
      a.href = `/database/map/info/${s.mid}`;
      a.addEventListener('click', (e) => { e.preventDefault(); e.stopPropagation(); navigate(`/database/map/info/${s.mid}`); });
      td.appendChild(a);
      tr.append(td, el('td', 'db-num', fmt(s.zoneCount)), el('td', 'db-num', fmt(s.totalCount)));
      sb.appendChild(tr);
    });
    if (!d.spawnMaps.length) {
      const tr = el('tr');
      const td = el('td', 'db-center', 'ไม่พบจุดเกิดถาวรในแผนที่ (อาจเป็นมอนสเตอร์อีเวนต์หรือบอสตามเวลา)');
      td.colSpan = 3;
      tr.appendChild(td);
      sb.appendChild(tr);
    }
    st.append(sh, sb);
    sw.appendChild(st);
    spCard.appendChild(sw);
    view.appendChild(spCard);
  }

  async function renderItemList(view, initialCat = 'all') {
    setActiveNav('items');
    let cat = initialCat || 'all';
    let cls = 'all';
    let page = 1;
    view.replaceChildren();
    view.appendChild(buildHeading('ฐานข้อมูลไอเทม (Items)', [{ label: 'Wiki', href: '/database' }, { label: 'ไอเทม' }]));

    const catRow = el('div', 'db-toolbar');
    const cats = [['all', 'ทั้งหมด'], ['weapon', 'อาวุธ'], ['armor', 'ชุดเกราะ'], ['fashion', 'แฟชั่น'], ['vehicle', 'พาหนะ'], ['consumable', 'ยา/ใช้งาน'], ['misc', 'อื่นๆ']];
    cats.forEach(([key, label]) => {
      const b = el('button', 'db-btn-sec' + (cat === key ? ' active' : ''), label);
      b.dataset.cat = key;
      b.addEventListener('click', () => {
        cat = key; page = 1;
        catRow.querySelectorAll('button').forEach((x) => x.classList.toggle('active', x.dataset.cat === cat));
        load();
      });
      catRow.appendChild(b);
    });
    view.appendChild(catRow);

    const toolbar = el('div', 'db-toolbar');
    const inp = el('input', 'db-input');
    inp.placeholder = 'ค้นหาชื่อไอเทม หรือเลข ItemID...';
    const selCls = el('select', 'db-select');
    [['all', 'ทุกสายอาชีพ'], ['martial', 'Martial (หมัด)'], ['brandish', 'Brandish (อาวุธ)'], ['chakra', 'Chakra (ESP)'], ['prana', 'Prana (ปืน/ซัพ)']].forEach(([v, l]) => {
      const o = el('option', '', l);
      o.value = v;
      selCls.appendChild(o);
    });
    const btn = el('button', 'db-btn', 'ค้นหา');
    toolbar.append(inp, selCls, btn);
    view.appendChild(toolbar);

    const wrap = el('div', 'db-table-wrap');
    const table = el('table', 'db-table');
    const thead = el('thead');
    const hr = el('tr');
    ['Icon', 'Item ID', 'Name', 'ATK', 'DEF', 'Dur', 'Max', 'ราคาซื้อ'].forEach((h, i) => {
      hr.appendChild(el('th', i >= 3 ? 'db-num' : '', h));
    });
    thead.appendChild(hr);
    const tbody = el('tbody');
    table.append(thead, tbody);
    wrap.appendChild(table);
    const pagerHost = el('div');
    view.append(wrap, pagerHost);

    async function load() {
      const qs = new URLSearchParams({ q: inp.value.trim(), category: cat, cls: selCls.value, page: String(page), pageSize: '25' });
      const d = await api('/api/database/items?' + qs.toString());
      tbody.replaceChildren();
      d.items.forEach((it) => {
        const tr = el('tr', 'db-row-link');
        tr.addEventListener('click', () => navigate(`/database/item/info/${it.itemId}`));
        const tdIc = el('td'); tdIc.appendChild(makeIcon(it.itemId));
        const tdN = el('td');
        const a = el('a', '', it.name || `Item #${it.itemId}`);
        a.href = `/database/item/info/${it.itemId}`;
        a.addEventListener('click', (e) => { e.preventDefault(); e.stopPropagation(); navigate(`/database/item/info/${it.itemId}`); });
        tdN.appendChild(a);
        tr.append(tdIc, el('td', '', `#${it.itemId}`), tdN, el('td', 'db-num', fmt(it.attack)), el('td', 'db-num', fmt(it.defence)), el('td', 'db-num', fmt(it.durability)), el('td', 'db-num', fmt(it.maxCount)), el('td', 'db-num', fmt(it.buyPrice)));
        tbody.appendChild(tr);
      });
      if (!d.items.length) {
        const tr = el('tr');
        const td = el('td', 'db-center', 'ไม่พบไอเทมที่ค้นหา');
        td.colSpan = 8;
        tr.appendChild(td);
        tbody.appendChild(tr);
      }
      pagerHost.replaceChildren(makePager(d.page, d.totalPages, (np) => { page = np; load(); }));
    }
    btn.addEventListener('click', () => { page = 1; load(); });
    selCls.addEventListener('change', () => { page = 1; load(); });
    inp.addEventListener('keydown', (e) => { if (e.key === 'Enter') { page = 1; load(); } });
    await load();
  }

  async function renderItemInfo(view, itemId) {
    setActiveNav('items');
    const d = await api(`/api/database/items/${itemId}`);
    const it = d.item;
    view.replaceChildren();
    view.appendChild(buildHeading(it.name || `Item #${it.itemId}`, [
      { label: 'Wiki', href: '/database' },
      { label: 'ไอเทม', href: '/database/items' },
      { label: `#${it.itemId}` }
    ]));

    const card = el('div', 'db-card');
    const head = el('div', 'db-detail-head');
    head.appendChild(makeIcon(it.itemId, true));
    const hText = el('div');
    hText.append(el('h2', '', it.name || `Item #${it.itemId}`), el('div', 'db-detail-sub', `ItemID: #${it.itemId} • ราคาซื้อ: ${fmt(it.buyPrice)} • Max Stack: ${fmt(it.maxCount)}`));
    head.appendChild(hText);
    card.appendChild(head);

    const sg = el('div', 'db-stats-grid');
    const statList = [
      ['Attack', it.attack], ['Defence', it.defence], ['Durability', it.durability], ['Repair', it.repair],
      ['HP', it.hp], ['SP', it.sp], ['Stamina', it.stamina],
      ['+STR', it.addStr], ['+DEX', it.addDex], ['+INT', it.addInt], ['+ESP', it.addEsp], ['+SPT', it.addSpt],
      ['+AP', it.addAp], ['+DP', it.addDp], ['+Martial', it.addMartial], ['+Brandish', it.addBrandish],
      ['Req STR', it.needStr], ['Req DEX', it.needDex], ['Req ESP', it.needEsp], ['Req SPT', it.needSpt],
      ['Req Martial', it.needMat], ['Req Brandish', it.needBra], ['Req Chakra', it.needChakra], ['Req Prana', it.needPrana]
    ].filter(([, v]) => Number(v) !== 0);
    if (!statList.length) statList.push(['ประเภท', `catag ${it.catag}`]);
    statList.forEach(([l, v]) => {
      const t = el('div', 'db-stat-tile');
      t.append(el('span', '', l), el('strong', '', typeof v === 'number' ? fmt(v) : v));
      sg.appendChild(t);
    });
    card.appendChild(sg);
    view.appendChild(card);

    // Upgrade Calculator (+1 to +9)
    const upg = d.upgradeTable || { probs: [], stages: [] };
    if ((upg.probs && upg.probs.length) || (upg.stages && upg.stages.length)) {
      const upgCard = el('div', 'db-card');
      upgCard.appendChild(el('h2', '', 'ตารางคำนวณค่าสถานะอัปเกรด (+1 ถึง +9)'));

      const probMap = new Map((upg.probs || []).map((p) => [Number(p.targetLevel), p]));
      const stageMap = new Map((upg.stages || []).map((s) => [Number(s.stage), s.variants || []]));
      let selectedStage = 1;

      const tabsRow = el('div', 'db-upg-tabs');
      const detailHost = el('div');

      function formatVariantBonus(v) {
        const parts = [];
        if (v.attack) parts.push(`ATK ${fmt(v.attack)}`);
        if (v.defence) parts.push(`DEF ${fmt(v.defence)}`);
        if (v.addAp) parts.push(`+AP ${fmt(v.addAp)}`);
        if (v.addDp) parts.push(`+DP ${fmt(v.addDp)}`);
        if (v.addStr) parts.push(`+STR ${fmt(v.addStr)}`);
        if (v.addDex) parts.push(`+DEX ${fmt(v.addDex)}`);
        if (v.addInt) parts.push(`+INT ${fmt(v.addInt)}`);
        if (v.addEsp) parts.push(`+ESP ${fmt(v.addEsp)}`);
        if (v.addSpt) parts.push(`+SPT ${fmt(v.addSpt)}`);
        if (v.incHp) parts.push(`+HP ${fmt(v.incHp)}`);
        if (v.incSta) parts.push(`+STA ${fmt(v.incSta)}`);
        if (v.incSp) parts.push(`+SP ${fmt(v.incSp)}`);
        if (v.addMartial) parts.push(`+Martial ${fmt(v.addMartial)}`);
        if (v.addBrandish) parts.push(`+Brandish ${fmt(v.addBrandish)}`);
        return parts.length ? parts.join(' • ') : '-';
      }

      function renderStage() {
        tabsRow.querySelectorAll('button').forEach((b) => b.classList.toggle('active', Number(b.dataset.stage) === selectedStage));
        detailHost.replaceChildren();

        const pr = probMap.get(selectedStage);
        if (pr) {
          const sumGrid = el('div', 'db-upg-summary');
          [
            [`ระดับเป้าหมาย`, `+${selectedStage}`],
            [`โอกาสสำเร็จ`, `${Number(pr.successPct).toFixed(2)}%`],
            [`คงเดิม (ไม่แตก)`, `${Number(pr.samePct).toFixed(2)}%`],
            [`ล้มเหลว/สูญหาย`, `${Number(pr.lostPct).toFixed(2)}%`],
            [`ค่าใช้จ่าย`, `${fmt(pr.cost)} เงินในเกม`]
          ].forEach(([l, val]) => {
            const tile = el('div', 'db-stat-tile');
            tile.append(el('span', '', l), el('strong', '', val));
            sumGrid.appendChild(tile);
          });
          detailHost.appendChild(sumGrid);
        }

        const variants = stageMap.get(selectedStage) || [];
        if (variants.length) {
          const vw = el('div', 'db-table-wrap');
          const vt = el('table', 'db-table');
          const vh = el('thead');
          const vhr = el('tr');
          ['Icon', 'Item ID', 'ชื่อไอเทมผลลัพธ์', 'ค่าสถานะ / โบนัส'].forEach((h) => vhr.appendChild(el('th', '', h)));
          vh.appendChild(vhr);
          const vb = el('tbody');
          variants.forEach((v) => {
            const tr = el('tr');
            const tdIc = el('td');
            tdIc.appendChild(makeIcon(v.itemId));
            tr.append(tdIc, el('td', '', `#${v.itemId}`), el('td', '', v.name || `#${v.itemId}`), el('td', '', formatVariantBonus(v)));
            vb.appendChild(tr);
          });
          vt.append(vh, vb);
          vw.appendChild(vt);
          detailHost.appendChild(vw);
        } else if (selectedStage >= 8) {
          detailHost.appendChild(el('div', 'db-upg-note', 'หมายเหตุ: ตาราง UpgradeInfo ในฐานข้อมูลเกมกำหนดรหัสผลลัพธ์ไว้ถึง +7 ส่วนระดับ +8 และ +9 แสดงอัตราสำเร็จและค่าใช้จ่ายจาก UpgradeProb'));
        } else {
          detailHost.appendChild(el('div', 'db-upg-note', `ไม่มีข้อมูลไอเทมผลลัพธ์เฉพาะระดับ +${selectedStage} สำหรับไอเทมนี้ในตาราง UpgradeInfo`));
        }
      }

      for (let st = 1; st <= 9; st++) {
        const b = el('button', 'db-btn-sec' + (st === selectedStage ? ' active' : ''), `+${st}`);
        b.type = 'button';
        b.dataset.stage = String(st);
        b.addEventListener('click', () => { selectedStage = st; renderStage(); });
        tabsRow.appendChild(b);
      }
      upgCard.append(tabsRow, detailHost);
      renderStage();

      if (upg.probs && upg.probs.length) {
        upgCard.appendChild(el('div', 'db-upg-note', 'ตารางภาพรวมโอกาสอัปเกรดทั้งหมด (+1 ถึง +9 จาก UpgradeProb):'));
        const pw = el('div', 'db-table-wrap');
        const pt = el('table', 'db-table');
        const ph = el('thead');
        const phr = el('tr');
        ['ระดับ', 'สำเร็จ', 'คงเดิม', 'สูญหาย', 'ค่าใช้จ่าย'].forEach((h, i) => phr.appendChild(el('th', i > 0 ? 'db-num' : '', h)));
        ph.appendChild(phr);
        const pb = el('tbody');
        upg.probs.forEach((pr) => {
          const tr = el('tr');
          const tdS = el('td', 'db-num'); tdS.appendChild(el('span', 'db-badge db-badge-prob', `${Number(pr.successPct).toFixed(2)}%`));
          const tdM = el('td', 'db-num'); tdM.appendChild(el('span', 'db-badge db-badge-same', `${Number(pr.samePct).toFixed(2)}%`));
          const tdL = el('td', 'db-num'); tdL.appendChild(el('span', 'db-badge db-badge-lost', `${Number(pr.lostPct).toFixed(2)}%`));
          tr.append(el('td', '', `+${pr.targetLevel}`), tdS, tdM, tdL, el('td', 'db-num', fmt(pr.cost)));
          pb.appendChild(tr);
        });
        pt.append(ph, pb);
        pw.appendChild(pt);
        upgCard.appendChild(pw);
      }

      view.appendChild(upgCard);
    }

    // Dropped By
    const drCard = el('div', 'db-card');
    drCard.appendChild(el('h2', '', 'ดรอปจากมอนสเตอร์ (Dropped By)'));
    const dw = el('div', 'db-table-wrap');
    const dt = el('table', 'db-table');
    const dh = el('thead');
    const dhr = el('tr');
    ['Monster', 'Level', 'ประเภท', 'อัตราดรอป'].forEach((h, i) => dhr.appendChild(el('th', i === 1 || i === 3 ? 'db-num' : '', h)));
    dh.appendChild(dhr);
    const db = el('tbody');
    d.droppedBy.forEach((m) => {
      const tr = el('tr', 'db-row-link');
      tr.addEventListener('click', () => navigate(`/database/monster/info/${m.propId}`));
      const tdN = el('td');
      const a = el('a', '', m.name);
      a.href = `/database/monster/info/${m.propId}`;
      a.addEventListener('click', (e) => { e.preventDefault(); e.stopPropagation(); navigate(`/database/monster/info/${m.propId}`); });
      tdN.appendChild(a);
      const tdSrc = el('td');
      tdSrc.appendChild(el('span', m.source === 'boss' ? 'db-badge db-badge-boss' : 'db-badge db-badge-off', m.source === 'boss' ? 'BOSS' : 'Normal'));
      const tdPr = el('td', 'db-num');
      tdPr.appendChild(el('span', 'db-badge db-badge-prob', m.probPercent != null ? `${Number(m.probPercent).toFixed(3)}%` : `Term ${m.maxTerm}`));
      tr.append(tdN, el('td', 'db-num', fmt(m.level)), tdSrc, tdPr);
      db.appendChild(tr);
    });
    if (!d.droppedBy.length) {
      const tr = el('tr');
      const td = el('td', 'db-center', 'ไม่มีข้อมูลมอนสเตอร์ที่ดรอปไอเทมนี้');
      td.colSpan = 4;
      tr.appendChild(td);
      db.appendChild(tr);
    }
    dt.append(dh, db);
    dw.appendChild(dt);
    drCard.appendChild(dw);
    view.appendChild(drCard);

    if (d.stores && d.stores.length) {
      const stCard = el('div', 'db-card');
      stCard.appendChild(el('h2', '', 'มีวางขายในร้านค้า NPC'));
      const sw = el('div', 'db-table-wrap');
      const st = el('table', 'db-table');
      const sh = el('thead');
      const shr = el('tr');
      ['ร้านค้า', 'แผนที่', 'จำนวนสต็อก'].forEach((h, i) => shr.appendChild(el('th', i === 2 ? 'db-num' : '', h)));
      sh.appendChild(shr);
      const sb = el('tbody');
      d.stores.forEach((s) => {
        const tr = el('tr');
        tr.append(el('td', '', s.storeName || `Store #${s.storeId}`), el('td', '', s.mapName ? `${s.mapName} (#${s.mapId})` : '-'), el('td', 'db-num', fmt(s.maxStored)));
        sb.appendChild(tr);
      });
      st.append(sh, sb);
      sw.appendChild(st);
      stCard.appendChild(sw);
      view.appendChild(stCard);
    }
  }

  async function renderRanking(view) {
    setActiveNav('ranking');
    let cls = 'all';
    view.replaceChildren();
    view.appendChild(buildHeading('อันดับผู้เล่น (Ranking Top 50)', [{ label: 'Wiki', href: '/database' }, { label: 'Ranking' }]));

    const toolbar = el('div', 'db-toolbar');
    [['all', 'ทั้งหมด'], ['martial', 'Martial (หมัด)'], ['brandish', 'Brandish (อาวุธ)'], ['chakra', 'Chakra (ESP)'], ['prana', 'Prana (ปืน/ซัพ)']].forEach(([k, lbl]) => {
      const b = el('button', 'db-btn-sec' + (cls === k ? ' active' : ''), lbl);
      b.dataset.cls = k;
      b.addEventListener('click', () => {
        cls = k;
        toolbar.querySelectorAll('button').forEach((x) => x.classList.toggle('active', x.dataset.cls === cls));
        load();
      });
      toolbar.appendChild(b);
    });
    view.appendChild(toolbar);

    const wrap = el('div', 'db-table-wrap');
    const table = el('table', 'db-table');
    const thead = el('thead');
    const hr = el('tr');
    ['No', 'ชื่อตัวละคร', 'Level', 'อาชีพ', 'Fame', 'สถานะ'].forEach((h, i) => hr.appendChild(el('th', i === 2 || i === 4 ? 'db-num' : '', h)));
    thead.appendChild(hr);
    const tbody = el('tbody');
    table.append(thead, tbody);
    wrap.appendChild(table);
    view.appendChild(wrap);

    async function load() {
      const d = await api('/api/database/ranking?cls=' + encodeURIComponent(cls));
      tbody.replaceChildren();
      d.players.forEach((p) => {
        const tr = el('tr');
        const tdName = el('td');
        tdName.appendChild(document.createTextNode(p.charName || '-'));
        if (p.isVip) {
          tdName.appendChild(el('span', 'db-badge db-badge-vip', '[VIP]'));
        }
        const tdSt = el('td');
        tdSt.appendChild(el('span', p.online ? 'db-badge db-badge-online' : 'db-badge db-badge-off', p.online ? 'ออนไลน์' : 'ออฟไลน์'));
        tr.append(el('td', '', `#${p.rank}`), tdName, el('td', 'db-num', fmt(p.level)), el('td', '', p.className), el('td', 'db-num', fmt(p.fame)), tdSt);
        tbody.appendChild(tr);
      });
      if (!d.players.length) {
        const tr = el('tr');
        const td = el('td', 'db-center', 'ยังไม่มีข้อมูลตัวละครในหมวดนี้');
        td.colSpan = 6;
        tr.appendChild(td);
        tbody.appendChild(tr);
      }
    }
    await load();
  }

  async function renderBossLog(view) {
    setActiveNav('boss');
    const d = await api('/api/database/boss');
    bossRows = (d.bosses || []).map((b) => Object.assign({}, b));
    view.replaceChildren();
    view.appendChild(buildHeading('ตารางเวลาบอส & Boss Log', [{ label: 'Wiki', href: '/database' }, { label: 'Boss' }]));

    const grid = el('div', 'db-boss-grid');
    const timerEls = [];
    bossRows.forEach((b) => {
      const card = el('div', 'db-boss-card');
      card.append(el('h3', '', b.bossName), el('div', 'db-boss-meta', `แผนที่: ${b.mapName}`));
      const tEl = el('div', 'db-boss-timer', formatCountdown(b.secondsUntilNext));
      timerEls.push({ b, tEl });
      card.append(tEl, el('div', 'db-boss-meta', `เกิดรอบถัดไป: ${b.nextSpawnThai} น. (เวลาไทย) • รอบ: ${b.spawnTimesCsv}`));
      if (b.note) card.appendChild(el('div', 'db-boss-meta', b.note));
      grid.appendChild(card);
    });
    if (!bossRows.length) {
      grid.appendChild(el('div', 'db-card', 'ยังไม่มีข้อมูลตารางบอสที่เปิดใช้งาน'));
    }
    view.appendChild(grid);

    bossTickTimer = setInterval(() => {
      timerEls.forEach(({ b, tEl }) => {
        if (b.secondsUntilNext > 0) b.secondsUntilNext -= 1;
        tEl.textContent = formatCountdown(b.secondsUntilNext);
      });
    }, 1000);

    const kCard = el('div', 'db-card');
    kCard.appendChild(el('h2', '', 'ประวัติการสังหารบอสล่าสุด (BossKill)'));
    const kw = el('div', 'db-table-wrap');
    const kt = el('table', 'db-table');
    const kh = el('thead');
    const khr = el('tr');
    ['เวลา', 'ผู้สังหาร', 'บอส', 'แผนที่'].forEach((h) => khr.appendChild(el('th', '', h)));
    kh.appendChild(khr);
    const kb = el('tbody');
    (d.recentKills || []).forEach((k) => {
      const tr = el('tr');
      tr.append(el('td', '', fmtDate(k.killTime)), el('td', '', k.charName || '-'), el('td', '', k.bossName || `#${k.bossPropId}`), el('td', '', k.mapName || `#${k.mapId}`));
      kb.appendChild(tr);
    });
    if (!(d.recentKills || []).length) {
      const tr = el('tr');
      const td = el('td', 'db-center', 'ยังไม่มีประวัติการสังหารบอส');
      td.colSpan = 4;
      tr.appendChild(td);
      kb.appendChild(tr);
    }
    kt.append(kh, kb);
    kw.appendChild(kt);
    kCard.appendChild(kw);
    view.appendChild(kCard);
  }

  async function renderServerInfo(view) {
    setActiveNav('info');
    const d = await api('/api/database/info');
    view.replaceChildren();
    view.appendChild(buildHeading(`${d.serverName || 'N-Station • N-age 9.0'} (${d.version || 'v3.0.0'})`, [
      { label: 'Wiki', href: '/database' },
      { label: 'ข้อมูลเซิร์ฟเวอร์ & Patch Notes' }
    ]));

    const infoCard = el('div', 'db-card');
    infoCard.appendChild(el('h2', '', 'รายละเอียดเซิร์ฟเวอร์ & อัตราพอยต์'));
    const sg = el('div', 'db-stats-grid');
    const mb = ((Number(d.patch?.totalBytes || 0)) / (1024 * 1024)).toFixed(2);
    [
      ['เวอร์ชัน', d.version || 'v3.0.0'],
      ['เรทเติมเงิน', `1 ฿ = ${fmt(d.pointsPerBaht)} Pt`],
      ['แต้มออนไลน์', `+${fmt(d.onlinePointsPerPulse)} OP / ${fmt(d.onlinePulseMinutes)} นาที`],
      ['เช็คอินรายวัน', `+${fmt(d.dailyCheckinOnlinePoints)} OP`],
      ['แพตช์ล่าสุด', d.patch?.patchVersion || '0'],
      ['ไฟล์แพตช์', `${fmt(d.patch?.fileCount || 0)} ไฟล์ (${mb} MB)`]
    ].forEach(([l, v]) => {
      const t = el('div', 'db-stat-tile');
      t.append(el('span', '', l), el('strong', '', v));
      sg.appendChild(t);
    });
    infoCard.appendChild(sg);

    const links = el('div', 'db-toolbar');
    const regA = el('a', 'db-btn', 'สมัครไอดีเกม');
    regA.href = '/';
    const memA = el('a', 'db-btn-sec', 'เข้าหน้าสมาชิก / เว็บมอลล์');
    memA.href = '/member';
    const manA = el('a', 'db-btn-sec', 'ดาวน์โหลด Manifest แพตช์');
    manA.href = '/patch/manifest.json';
    manA.target = '_blank';
    manA.rel = 'noopener noreferrer';
    links.append(regA, memA, manA);
    if (d.discordUrl && /^https:\/\//i.test(d.discordUrl)) {
      const discA = el('a', 'db-discord-btn', 'เข้าร่วม Discord');
      discA.href = d.discordUrl;
      discA.target = '_blank';
      discA.rel = 'noopener noreferrer';
      links.appendChild(discA);
    }
    infoCard.appendChild(el('div', 'db-upg-note', 'อัปเดตตัวเกมอัตโนมัติผ่าน Nage9-Launcher.exe (ตรวจสอบ SHA-256 และ TLS Cert Pinning ทุกไฟล์)'));
    infoCard.appendChild(links);
    view.appendChild(infoCard);

    const logCard = el('div', 'db-card');
    logCard.appendChild(el('h2', '', 'ประวัติการอัปเดต (Patch Notes Changelog)'));
    const list = el('div', 'db-changelog-list');
    (d.changelog || []).forEach((c) => {
      const item = el('div', 'db-changelog-card');
      const hd = el('div', 'db-changelog-head');
      hd.appendChild(el('h3', '', `${c.version} — ${c.title}`));
      hd.appendChild(el('span', 'db-badge db-badge-prob', c.date || ''));
      const ul = el('ul', 'db-changelog-ul');
      (c.items || []).forEach((line) => ul.appendChild(el('li', '', line)));
      item.append(hd, ul);
      list.appendChild(item);
    });
    logCard.appendChild(list);
    view.appendChild(logCard);
  }

  async function route() {
    clearBossTimer();
    const view = $('#db-view');
    const p = location.pathname.replace(/\/+$/, '') || '/database';
    view.replaceChildren(el('div', 'db-loading', 'กำลังโหลดข้อมูล...'));
    try {
      let m;
      if (p === '/database') await renderHome(view);
      else if (p === '/database/info') await renderServerInfo(view);
      else if (p === '/database/map') await renderMapList(view);
      else if ((m = p.match(/^\/database\/map\/info\/(\d+)$/))) await renderMapInfo(view, Number(m[1]));
      else if (p === '/database/monster') await renderMonsterList(view);
      else if ((m = p.match(/^\/database\/monster\/info\/(\d+)$/))) await renderMonsterInfo(view, Number(m[1]));
      else if (p === '/database/items') await renderItemList(view, 'all');
      else if ((m = p.match(/^\/database\/items\/([a-z0-9_-]+)$/i))) await renderItemList(view, m[1].toLowerCase());
      else if ((m = p.match(/^\/database\/item\/info\/(\d+)$/))) await renderItemInfo(view, Number(m[1]));
      else if (p === '/ranking' || p === '/database/ranking') await renderRanking(view);
      else if (p === '/boss-log' || p === '/database/boss') await renderBossLog(view);
      else await renderHome(view);
    } catch (err) {
      view.replaceChildren(el('div', 'db-error', err.message || 'เกิดข้อผิดพลาดในการโหลดข้อมูล'));
    }
  }

  document.addEventListener('click', (e) => {
    const a = e.target.closest('a[data-nav]');
    if (!a) return;
    e.preventDefault();
    navigate(a.getAttribute('href'));
  });
  window.addEventListener('popstate', route);
  $('#db-menu-toggle')?.addEventListener('click', () => {
    $('.db-shell')?.classList.toggle('sidebar-collapsed');
  });

  loadSummary();
  route();
})();
