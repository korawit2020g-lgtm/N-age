(() => {
  let csrf = '';
  const $ = (s) => document.querySelector(s);
  const $$ = (s) => Array.from(document.querySelectorAll(s));
  const fmt = (n) => Number(n || 0).toLocaleString('th-TH');

  function toast(msg, isErr = false) {
    const el = $('#toast');
    el.textContent = msg;
    el.className = 'm-toast ' + (isErr ? 'err' : 'ok');
    el.hidden = false;
    clearTimeout(el._t);
    el._t = setTimeout(() => { el.hidden = true; }, 6000);
  }

  function el(tag, cls, text) {
    const n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text !== undefined) n.textContent = text;
    return n;
  }

  async function ensureCsrf() {
    const r = await fetch('/api/csrf', { credentials: 'same-origin' });
    csrf = (await r.json()).token;
  }

  async function api(url, opts = {}) {
    if (!csrf && opts.method && opts.method !== 'GET') await ensureCsrf();
    const headers = Object.assign({}, opts.headers || {});
    if (opts.method && opts.method !== 'GET') headers['X-CSRF-TOKEN'] = csrf;
    if (opts.json !== undefined) {
      headers['Content-Type'] = 'application/json';
      opts.body = JSON.stringify(opts.json);
      delete opts.json;
    }
    const r = await fetch(url, Object.assign({ credentials: 'same-origin', headers }, opts));
    if (r.status === 401) { location.href = '/admin/login'; return null; }
    const data = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(data.error || `เกิดข้อผิดพลาด (${r.status})`);
    return data;
  }

  async function loadOverview() {
    const d = await api('/api/admin/shop/overview');
    if (!d) return;

    $('#kpi-pending').textContent = fmt(d.stats.pendingOrders);
    $('#kpi-baht').textContent = fmt(d.stats.approvedBaht);
    $('#kpi-inbox').textContent = fmt(d.stats.pendingInbox);
    $('#kpi-wallets').textContent = fmt(d.stats.walletsCount);

    // Fill settings form
    const sf = $('#shop-settings-form');
    ['BankName', 'PromptPayNumber', 'PromptPayName', 'PointsPerBaht', 'MinTopupBaht', 'PromoSeasonName', 'SlipVerifyMode', 'SlipVerifyEndpoint',
      'TmwApiUrl', 'TmwUser', 'TmwConId', 'TmwPromptPayType', 'TmwPromptPayNo', 'TmwPromptPayName', 'TmwAccountNo',
      'DiscordUrl', 'OnlinePointsPerPulse', 'OnlinePulseMinutes', 'DailyCheckinOnlinePoints'].forEach((k) => {
      if (sf.elements[k] && d.settings[k] !== undefined && d.settings[k] !== null) sf.elements[k].value = d.settings[k];
    });
    if (sf.elements.TmwEnabled) sf.elements.TmwEnabled.checked = !!d.settings.TmwEnabled;
    if (sf.elements.TmwDummyMode) sf.elements.TmwDummyMode.checked = !!d.settings.TmwDummyMode;

    // Topup orders table
    const tb = $('#admin-topups-table tbody');
    tb.replaceChildren();
    (d.topups || []).forEach((o) => {
      const tr = el('tr');
      tr.appendChild(el('td', 'm-mono', o.OrderId));
      tr.appendChild(el('td', '', o.LoginId));
      tr.appendChild(el('td', '', fmt(o.AmountBaht)));
      tr.appendChild(el('td', '', fmt(o.PointsAwarded)));
      tr.appendChild(el('td', 'm-muted', o.TransferRef || '-'));

      const tdSlip = el('td');
      if (o.SlipFileName) {
        const bView = el('button', 'm-btn-secondary', 'ดูสลิป');
        bView.type = 'button';
        bView.addEventListener('click', () => {
          $('#slip-dialog-title').textContent = `สลิป ${o.OrderId} (${o.LoginId} • ${fmt(o.AmountBaht)} บาท)`;
          $('#slip-dialog-img').src = `/api/admin/shop/slips/${encodeURIComponent(o.SlipFileName)}`;
          $('#slip-dialog').showModal();
        });
        tdSlip.appendChild(bView);
      } else if (o.Channel === 'tmweasy_qr') {
        tdSlip.appendChild(el('span', 'm-pill ok', 'QR อัตโนมัติ'));
      } else if (o.Channel === 'tmweasy_dummy') {
        tdSlip.appendChild(el('span', 'm-pill warn', 'DUMMY QR'));
      } else {
        tdSlip.textContent = '-';
      }
      tr.appendChild(tdSlip);

      const tdSt = el('td');
      const stCls = o.Status === 'approved' ? 'm-pill ok' : o.Status === 'rejected' ? 'm-pill err' : 'm-pill warn';
      tdSt.appendChild(el('span', stCls, o.Status));
      tr.appendChild(tdSt);

      const tdAct = el('td');
      if (o.Status === 'pending') {
        const bOk = el('button', 'm-btn-teal', 'อนุมัติ');
        bOk.type = 'button';
        bOk.style.marginRight = '6px';
        bOk.addEventListener('click', async () => {
          const reason = prompt(`ยืนยันอนุมัติ ${o.OrderId} (${fmt(o.AmountBaht)} บาท -> +${fmt(o.PointsAwarded)} พอยต์)?\nระบุหมายเหตุ:`, 'ตรวจสอบสลิปยอดตรงเรียบร้อย');
          if (!reason) return;
          try {
            await api(`/api/admin/shop/topups/${encodeURIComponent(o.OrderId)}/review`, { method: 'POST', json: { approve: true, reason } });
            toast(`อนุมัติ ${o.OrderId} แล้ว`);
            await loadOverview();
          } catch (e) { toast(e.message, true); }
        });
        const bNo = el('button', 'm-btn-danger', 'ปฏิเสธ');
        bNo.type = 'button';
        bNo.addEventListener('click', async () => {
          const reason = prompt(`เหตุผลที่ปฏิเสธ ${o.OrderId}:`, 'ไม่พบยอดโอนหรือสลิปไม่ตรง');
          if (!reason) return;
          try {
            await api(`/api/admin/shop/topups/${encodeURIComponent(o.OrderId)}/review`, { method: 'POST', json: { approve: false, reason } });
            toast(`ปฏิเสธ ${o.OrderId} แล้ว`);
            await loadOverview();
          } catch (e) { toast(e.message, true); }
        });
        tdAct.appendChild(bOk);
        tdAct.appendChild(bNo);
      } else {
        tdAct.textContent = o.ReviewedBy || '-';
      }
      tr.appendChild(tdAct);
      tb.appendChild(tr);
    });

    // Wallets table
    const wb = $('#admin-wallets-table tbody');
    wb.replaceChildren();
    (d.wallets || []).forEach((w) => {
      const tr = el('tr');
      tr.style.cursor = 'pointer';
      tr.title = 'คลิกเพื่อเลือกบัญชีนี้สำหรับแอดพอยต์';
      tr.addEventListener('click', () => {
        const inp = $('#wallet-adjust-form')?.elements?.loginId;
        if (inp) { inp.value = w.LoginId; inp.focus(); }
      });
      tr.appendChild(el('td', '', w.LoginId));
      tr.appendChild(el('td', 'm-accent-orange', fmt(w.PointsBalance)));
      tr.appendChild(el('td', 'm-accent-teal', fmt(w.OnlinePoints || 0)));
      tr.appendChild(el('td', 'm-accent-blue', fmt(w.SeasonTopupBaht)));
      tr.appendChild(el('td', '', fmt(w.TotalTopupBaht)));
      wb.appendChild(tr);
    });

    // Mall table
    const catNames = { fashion_set: 'แฟชั่นเซ็ต', fashion_head: 'ประดับ/หมวก', vehicle: 'พาหนะ', utility: 'ช่วยเล่น', rare: 'ของแรร์', online_shop: 'แต้มออนไลน์' };
    const mb = $('#admin-mall-table tbody');
    mb.replaceChildren();
    (d.mall || []).forEach((m) => {
      const tr = el('tr');
      tr.appendChild(el('td', '', m.MallId));
      tr.appendChild(el('td', '', catNames[m.Category] || m.Category));
      const tdTitle = el('td');
      const wrap = el('div');
      wrap.style.display = 'flex';
      wrap.style.alignItems = 'center';
      wrap.style.gap = '6px';
      (m.items || []).slice(0, 3).forEach((it) => {
        const img = document.createElement('img');
        img.className = 'm-icon-sm';
        img.src = `/api/item-icon/${Number(it.itemId)}`;
        img.alt = '';
        wrap.appendChild(img);
      });
      const titleSpan = el('span', '', m.Title + (m.Badge ? ` [${m.Badge}]` : ''));
      wrap.appendChild(titleSpan);
      tdTitle.appendChild(wrap);
      tr.appendChild(tdTitle);
      tr.appendChild(el('td', 'm-accent-orange', `${fmt(m.PricePoints)} ${String(m.CurrencyType || 'points') === 'online' ? 'OP' : 'Pt'}`));
      const stockText = m.StockLimit == null
        ? `ขายแล้ว ${fmt(m.SoldCount)} / ไม่จำกัด`
        : `เหลือ ${fmt(Math.max(0, Number(m.StockLimit) - Number(m.SoldCount)))} / ${fmt(m.StockLimit)} (ขาย ${fmt(m.SoldCount)})`;
      tr.appendChild(el('td', '', stockText));
      const tdEn = el('td');
      tdEn.appendChild(el('span', m.Enabled ? 'm-pill ok' : 'm-pill warn', m.Enabled ? 'เปิดขาย' : 'ปิดไว้'));
      tr.appendChild(tdEn);
      const td = el('td');
      const bEdit = el('button', 'm-btn-secondary', 'แก้ไข');
      bEdit.type = 'button';
      bEdit.style.marginRight = '6px';
      bEdit.addEventListener('click', () => loadMallForEdit(m));
      const bDel = el('button', 'm-btn-danger', 'ลบ');
      bDel.type = 'button';
      bDel.addEventListener('click', async () => {
        const reason = prompt(`ยืนยันลบสินค้า "${m.Title}"? เหตุผล:`, 'ปรับรายการสินค้าเว็บมอลล์');
        if (!reason) return;
        try {
          await api(`/api/admin/shop/mall/${m.MallId}?reason=${encodeURIComponent(reason)}`, { method: 'DELETE' });
          toast('ลบสินค้าแล้ว');
          await loadOverview();
        } catch (e) { toast(e.message, true); }
      });
      td.appendChild(bEdit);
      td.appendChild(bDel);
      tr.appendChild(td);
      mb.appendChild(tr);
    });

    // Tiers table
    const tib = $('#admin-tiers-table tbody');
    tib.replaceChildren();
    (d.tiers || []).forEach((t) => {
      const tr = el('tr');
      tr.appendChild(el('td', '', t.TierId));
      tr.appendChild(el('td', 'm-accent-blue', fmt(t.ThresholdBaht)));
      tr.appendChild(el('td', '', t.Title));
      tr.appendChild(el('td', '', `+${fmt(t.BonusPoints)}`));
      tr.appendChild(el('td', 'm-muted', (t.items || []).map((i) => `${i.label || i.itemId} x${i.count}`).join(', ')));
      const td = el('td');
      const bDel = el('button', 'm-btn-danger', 'ลบ');
      bDel.type = 'button';
      bDel.addEventListener('click', async () => {
        const reason = prompt(`ยืนยันลบขั้นโปรโมชั่น "${t.Title}"? เหตุผล:`, 'ปรับขั้นโปรโมชั่นสะสม');
        if (!reason) return;
        try {
          await api(`/api/admin/shop/tiers/${t.TierId}?reason=${encodeURIComponent(reason)}`, { method: 'DELETE' });
          toast('ลบขั้นโปรโมชั่นแล้ว');
          await loadOverview();
        } catch (e) { toast(e.message, true); }
      });
      td.appendChild(bDel);
      tr.appendChild(td);
      tib.appendChild(tr);
    });

    // Redeem codes table
    const rcb = $('#admin-redeem-table tbody');
    if (rcb) {
      rcb.replaceChildren();
      (d.redeemCodes || []).forEach((rc) => {
        const tr = el('tr');
        tr.appendChild(el('td', 'm-mono', rc.Code));
        tr.appendChild(el('td', '', rc.Title));
        tr.appendChild(el('td', '', `+${fmt(rc.BonusPoints)} Pt / +${fmt(rc.BonusOnlinePoints)} OP`));
        tr.appendChild(el('td', '', rc.MaxUses == null ? `${fmt(rc.UsedCount)} / ∞` : `${fmt(rc.UsedCount)} / ${fmt(rc.MaxUses)}`));
        const tdEn = el('td');
        tdEn.appendChild(el('span', rc.Enabled ? 'm-pill ok' : 'm-pill warn', rc.Enabled ? 'เปิด' : 'ปิด'));
        tr.appendChild(tdEn);
        const td = el('td');
        const bDel = el('button', 'm-btn-danger', 'ลบ');
        bDel.type = 'button';
        bDel.addEventListener('click', async () => {
          const reason = prompt(`ยืนยันลบโค้ด "${rc.Code}"? เหตุผล:`, 'ปิดโค้ดกิจกรรม');
          if (!reason) return;
          try {
            await api(`/api/admin/shop/redeem-codes/${rc.CodeId}?reason=${encodeURIComponent(reason)}`, { method: 'DELETE' });
            toast('ลบโค้ดแล้ว');
            await loadOverview();
          } catch (e) { toast(e.message, true); }
        });
        td.appendChild(bDel);
        tr.appendChild(td);
        rcb.appendChild(tr);
      });
    }

    // Level rewards table
    const lrb = $('#admin-levelrewards-table tbody');
    if (lrb) {
      lrb.replaceChildren();
      (d.levelRewards || []).forEach((lr) => {
        const tr = el('tr');
        tr.appendChild(el('td', 'm-accent-blue', `Lv.${lr.RequiredLevel}`));
        tr.appendChild(el('td', '', lr.Title));
        tr.appendChild(el('td', '', `+${fmt(lr.BonusPoints)} Pt / +${fmt(lr.BonusOnlinePoints)} OP`));
        tr.appendChild(el('td', 'm-muted', (lr.items || []).map((i) => `${i.label || i.itemId} x${i.count}`).join(', ') || '-'));
        const tdEn = el('td');
        tdEn.appendChild(el('span', lr.Enabled ? 'm-pill ok' : 'm-pill warn', lr.Enabled ? 'เปิด' : 'ปิด'));
        tr.appendChild(tdEn);
        const td = el('td');
        const bDel = el('button', 'm-btn-danger', 'ลบ');
        bDel.type = 'button';
        bDel.addEventListener('click', async () => {
          const reason = prompt(`ยืนยันลบรางวัล "${lr.Title}"? เหตุผล:`, 'ปรับรางวัลเลเวล');
          if (!reason) return;
          try {
            await api(`/api/admin/shop/level-rewards/${lr.RewardId}?reason=${encodeURIComponent(reason)}`, { method: 'DELETE' });
            toast('ลบรางวัลแล้ว');
            await loadOverview();
          } catch (e) { toast(e.message, true); }
        });
        td.appendChild(bDel);
        tr.appendChild(td);
        lrb.appendChild(tr);
      });
    }

    // Boss schedules table
    const bsb = $('#admin-bosses-table tbody');
    if (bsb) {
      bsb.replaceChildren();
      (d.bosses || []).forEach((b) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', b.BossName));
        tr.appendChild(el('td', '', b.MapName));
        tr.appendChild(el('td', 'm-mono', b.SpawnTimesCsv));
        const tdEn = el('td');
        tdEn.appendChild(el('span', b.Enabled ? 'm-pill ok' : 'm-pill warn', b.Enabled ? 'เปิด' : 'ปิด'));
        tr.appendChild(tdEn);
        const td = el('td');
        const bDel = el('button', 'm-btn-danger', 'ลบ');
        bDel.type = 'button';
        bDel.addEventListener('click', async () => {
          const reason = prompt(`ยืนยันลบตารางบอส "${b.BossName}"? เหตุผล:`, 'ปรับตารางบอส');
          if (!reason) return;
          try {
            await api(`/api/admin/shop/bosses/${b.BossId}?reason=${encodeURIComponent(reason)}`, { method: 'DELETE' });
            toast('ลบตารางบอสแล้ว');
            await loadOverview();
          } catch (e) { toast(e.message, true); }
        });
        td.appendChild(bDel);
        tr.appendChild(td);
        bsb.appendChild(tr);
      });
    }
  }

  $$('#admin-tabs button').forEach((btn) => {
    btn.addEventListener('click', () => {
      $$('#admin-tabs button').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
      const t = btn.dataset.tab;
      $$('.m-tab-panel').forEach((p) => { p.hidden = p.id !== `atab-${t}`; });
    });
  });

  $('#slip-dialog-close').addEventListener('click', () => $('#slip-dialog').close());

  $('#shop-settings-form').addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    const keyVal = fd.get('SlipVerifyApiKey')?.toString();
    const tmwPwVal = fd.get('TmwPassword')?.toString();
    const tmwAcVal = fd.get('TmwAccode')?.toString();
    try {
      const res = await api('/api/admin/shop/settings', {
        method: 'PUT',
        json: {
          promptPayNumber: fd.get('PromptPayNumber'),
          promptPayName: fd.get('PromptPayName'),
          bankName: fd.get('BankName'),
          pointsPerBaht: Number(fd.get('PointsPerBaht')),
          minTopupBaht: Number(fd.get('MinTopupBaht')),
          slipVerifyMode: fd.get('SlipVerifyMode'),
          slipVerifyEndpoint: fd.get('SlipVerifyEndpoint'),
          slipVerifyApiKey: keyVal ? keyVal : null,
          promoSeasonName: fd.get('PromoSeasonName'),
          resetSeasonTopup: false,
          reason: fd.get('Reason'),
          tmwEnabled: !!e.target.elements.TmwEnabled?.checked,
          tmwApiUrl: fd.get('TmwApiUrl'),
          tmwUser: fd.get('TmwUser'),
          tmwPassword: tmwPwVal ? tmwPwVal : null,
          tmwConId: fd.get('TmwConId'),
          tmwPromptPayType: fd.get('TmwPromptPayType'),
          tmwPromptPayNo: fd.get('TmwPromptPayNo'),
          tmwPromptPayName: fd.get('TmwPromptPayName'),
          tmwAccode: tmwAcVal !== undefined && tmwAcVal !== '' ? tmwAcVal : null,
          tmwAccountNo: fd.get('TmwAccountNo'),
          tmwDummyMode: !!e.target.elements.TmwDummyMode?.checked,
          discordUrl: fd.get('DiscordUrl'),
          onlinePointsPerPulse: Number(fd.get('OnlinePointsPerPulse') || 5),
          onlinePulseMinutes: Number(fd.get('OnlinePulseMinutes') || 15),
          dailyCheckinOnlinePoints: Number(fd.get('DailyCheckinOnlinePoints') || 20)
        }
      });
      toast(res.message);
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $('#wallet-adjust-form').addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const res = await api('/api/admin/shop/wallets/adjust', {
        method: 'POST',
        json: {
          loginId: fd.get('loginId'),
          deltaPoints: Number(fd.get('deltaPoints')),
          deltaOnlinePoints: Number(fd.get('deltaOnlinePoints') || 0),
          addTopupBaht: Number(fd.get('addTopupBaht')),
          reason: fd.get('reason')
        }
      });
      toast(`ปรับยอด ${res.loginId} สำเร็จ (พอยต์คงเหลือ ${fmt(res.balance)})`);
      e.target.reset();
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  // --- Mall Item Bundle Picker with Real Item Icons ---
  let mallBundle = [{ itemId: 33006, count: 1, label: 'เสื้อทหารป่า' }];

  function normalizeBundleItems(list) {
    return list.map((it) => ({
      itemId: Number(it.itemId),
      count: Number(it.count),
      label: it.label == null ? '' : String(it.label)
    }));
  }

  function syncBundleToJson() {
    const f = $('#mall-add-form');
    if (f?.elements?.itemsJson) f.elements.itemsJson.value = JSON.stringify(mallBundle);
    renderBundlePreview();
  }

  function renderBundlePreview() {
    const box = $('#mall-bundle-preview');
    const cnt = $('#mall-bundle-count');
    if (cnt) cnt.textContent = String(mallBundle.length);
    if (!box) return;
    box.replaceChildren();
    mallBundle.forEach((it, idx) => {
      const itemId = Number(it.itemId);
      const count = Number(it.count);
      const row = el('div');
      row.style.cssText = 'display:flex;align-items:center;gap:8px;padding:4px 8px;border-radius:6px;background:rgba(255,255,255,.06);font-size:13px';
      const img = document.createElement('img');
      img.className = 'm-icon-sm';
      img.src = `/api/item-icon/${itemId}`;
      img.alt = '';
      const txt = el('span', '', `${it.label || ('Item #' + itemId)} (#${itemId}) x${count}`);
      txt.style.flex = '1';
      const rm = el('button', 'm-btn-danger', '×');
      rm.type = 'button';
      rm.style.padding = '2px 8px';
      rm.addEventListener('click', () => { mallBundle.splice(idx, 1); syncBundleToJson(); });
      row.append(img, txt, rm);
      box.appendChild(row);
    });
  }

  function loadMallForEdit(m) {
    const f = $('#mall-add-form');
    if (!f) return;
    f.elements.mallId.value = String(m.MallId);
    f.elements.category.value = m.Category || 'fashion_set';
    if (f.elements.currencyType) f.elements.currencyType.value = m.CurrencyType || 'points';
    f.elements.title.value = m.Title || '';
    f.elements.description.value = m.Description || '';
    f.elements.badge.value = m.Badge || '';
    f.elements.pricePoints.value = String(m.PricePoints || 100);
    f.elements.stockLimit.value = m.StockLimit == null ? '' : String(m.StockLimit);
    f.elements.sortOrder.value = String(m.SortOrder ?? 10);
    f.elements.enabled.checked = !!m.Enabled;
    f.elements.reason.value = `แก้ไขสินค้า #${m.MallId} ${m.Title}`;
    mallBundle = normalizeBundleItems(m.items || []);
    syncBundleToJson();
    $('#mall-form-heading').textContent = `แก้ไขสินค้า #${m.MallId}: ${m.Title}`;
    $('#mall-submit-btn').textContent = `บันทึกการแก้ไขสินค้า #${m.MallId}`;
    $('#mall-cancel-edit').hidden = false;
    f.scrollIntoView({ behavior: 'smooth', block: 'start' });
  }

  function resetMallFormMode() {
    const f = $('#mall-add-form');
    if (!f) return;
    f.reset();
    f.elements.mallId.value = '';
    f.elements.enabled.checked = true;
    f.elements.sortOrder.value = '10';
    f.elements.badge.value = 'NEW';
    f.elements.reason.value = 'เพิ่มสินค้าใหม่ในร้านค้าพ้อยต์';
    mallBundle = [];
    syncBundleToJson();
    $('#mall-form-heading').textContent = 'เพิ่มสินค้าแฟชั่น / ร้านค้าพ้อยต์ (ซิงก์ทั้งหน้าเว็บและปุ่ม SHOP ในเกม)';
    $('#mall-submit-btn').textContent = 'บันทึกสินค้าลงร้านค้า';
    $('#mall-cancel-edit').hidden = true;
  }

  $('#mall-cancel-edit')?.addEventListener('click', resetMallFormMode);

  async function searchMallItems() {
    const q = ($('#mall-item-search')?.value || '').trim();
    const resBox = $('#mall-item-results');
    if (!resBox) return;
    resBox.replaceChildren(el('div', 'm-muted', 'กำลังค้นหา...'));
    try {
      const rows = await api('/api/admin/items?q=' + encodeURIComponent(q));
      resBox.replaceChildren();
      if (!rows.length) { resBox.appendChild(el('div', 'm-muted', 'ไม่พบไอเท็มที่ตรงกัน')); return; }
      rows.slice(0, 30).forEach((r) => {
        const row = el('div');
        row.style.cssText = 'display:flex;align-items:center;gap:8px;padding:4px 6px;border-radius:6px;background:rgba(255,255,255,.04);font-size:12.5px';
        const img = document.createElement('img');
        img.className = 'm-icon-sm';
        img.src = `/api/item-icon/${r.ItemID}`;
        img.alt = '';
        const info = el('span', '', `#${r.ItemID} ${r.ItemName || ''} (max ${r.maxcount ?? 1})`);
        info.style.flex = '1';
        const addBtn = el('button', 'm-btn-teal', '+ เพิ่ม');
        addBtn.type = 'button';
        addBtn.style.padding = '2px 8px';
        addBtn.addEventListener('click', () => {
          const qty = Math.max(1, Math.min(255, Number($('#mall-item-qty')?.value || 1)));
          const existing = mallBundle.find((x) => Number(x.itemId) === Number(r.ItemID));
          if (existing) existing.count = Math.min(500, Number(existing.count) + qty);
          else mallBundle.push({ itemId: Number(r.ItemID), count: qty, label: String(r.ItemName || '').trim() });
          syncBundleToJson();
          const titleInp = $('#mall-add-form')?.elements?.title;
          if (titleInp && !titleInp.value.trim()) titleInp.value = String(r.ItemName || '').trim();
        });
        row.append(img, info, addBtn);
        resBox.appendChild(row);
      });
    } catch (err) {
      resBox.replaceChildren(el('div', 'm-muted', err.message));
    }
  }

  $('#mall-item-search-btn')?.addEventListener('click', searchMallItems);
  $('#mall-item-search')?.addEventListener('keydown', (e) => { if (e.key === 'Enter') { e.preventDefault(); searchMallItems(); } });
  $('#mall-add-form')?.elements?.itemsJson?.addEventListener('change', (e) => {
    try {
      const parsed = JSON.parse(e.target.value);
      if (Array.isArray(parsed)) { mallBundle = normalizeBundleItems(parsed); renderBundlePreview(); }
    } catch { }
  });
  renderBundlePreview();

  $('#mall-add-form').addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const rawItems = JSON.parse(fd.get('itemsJson'));
      if (!Array.isArray(rawItems)) throw new Error('รูปแบบรายการไอเท็มไม่ถูกต้อง');
      const items = normalizeBundleItems(rawItems);
      const rawId = (fd.get('mallId') || '').toString().trim();
      const rawStock = (fd.get('stockLimit') || '').toString().trim();
      const res = await api('/api/admin/shop/mall', {
        method: 'POST',
        json: {
          mallId: rawId ? Number(rawId) : null,
          category: fd.get('category'),
          currencyType: fd.get('currencyType') || 'points',
          title: fd.get('title'),
          description: fd.get('description'),
          badge: fd.get('badge'),
          pricePoints: Number(fd.get('pricePoints')),
          items,
          stockLimit: rawStock ? Number(rawStock) : null,
          enabled: !!e.target.elements.enabled.checked,
          sortOrder: Number(fd.get('sortOrder') || 10),
          reason: fd.get('reason')
        }
      });
      toast(res.message);
      resetMallFormMode();
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $$('#wallet-adjust-form [data-pt]').forEach((b) => {
    b.addEventListener('click', () => {
      const f = $('#wallet-adjust-form');
      if (f?.elements?.deltaPoints) f.elements.deltaPoints.value = b.dataset.pt;
    });
  });
  $$('#wallet-adjust-form [data-baht]').forEach((b) => {
    b.addEventListener('click', () => {
      const f = $('#wallet-adjust-form');
      if (f?.elements?.addTopupBaht) f.elements.addTopupBaht.value = b.dataset.baht;
    });
  });

  $('#redeem-admin-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const items = JSON.parse(fd.get('itemsJson') || '[]');
      const rawMax = (fd.get('maxUses') || '').toString().trim();
      const rawId = (fd.get('codeId') || '').toString().trim();
      const res = await api('/api/admin/shop/redeem-codes', {
        method: 'POST',
        json: {
          codeId: rawId ? Number(rawId) : null,
          code: fd.get('code'),
          title: fd.get('title'),
          bonusPoints: Number(fd.get('bonusPoints') || 0),
          bonusOnlinePoints: Number(fd.get('bonusOnlinePoints') || 0),
          items: normalizeBundleItems(Array.isArray(items) ? items : []),
          maxUses: rawMax ? Number(rawMax) : null,
          expiresUtc: null,
          enabled: !!e.target.elements.enabled.checked,
          reason: fd.get('reason')
        }
      });
      toast(res.message);
      e.target.reset();
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $('#levelreward-admin-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const items = JSON.parse(fd.get('itemsJson') || '[]');
      const rawId = (fd.get('rewardId') || '').toString().trim();
      const res = await api('/api/admin/shop/level-rewards', {
        method: 'POST',
        json: {
          rewardId: rawId ? Number(rawId) : null,
          requiredLevel: Number(fd.get('requiredLevel')),
          title: fd.get('title'),
          description: fd.get('description') || '',
          bonusPoints: Number(fd.get('bonusPoints') || 0),
          bonusOnlinePoints: Number(fd.get('bonusOnlinePoints') || 0),
          items: normalizeBundleItems(Array.isArray(items) ? items : []),
          enabled: !!e.target.elements.enabled.checked,
          sortOrder: Number(fd.get('sortOrder') || 10),
          reason: fd.get('reason')
        }
      });
      toast(res.message);
      e.target.reset();
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $('#boss-admin-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const rawId = (fd.get('bossId') || '').toString().trim();
      const res = await api('/api/admin/shop/bosses', {
        method: 'POST',
        json: {
          bossId: rawId ? Number(rawId) : null,
          bossName: fd.get('bossName'),
          mapName: fd.get('mapName'),
          spawnTimesCsv: fd.get('spawnTimesCsv'),
          note: fd.get('note') || '',
          enabled: !!e.target.elements.enabled.checked,
          sortOrder: Number(fd.get('sortOrder') || 10),
          reason: fd.get('reason')
        }
      });
      toast(res.message);
      e.target.reset();
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  const ALLOWED_TABS = ['topups', 'settings', 'wallets', 'mall', 'tiers', 'redeem', 'levelrewards', 'bosses'];
  if (location.hash) {
    const t = location.hash.replace('#', '');
    if (ALLOWED_TABS.includes(t)) {
      const btn = $$('#admin-tabs button').find((b) => b.dataset.tab === t);
      if (btn) btn.click();
    }
  }

  (async () => {
    await ensureCsrf();
    await loadOverview();
  })();
})();
