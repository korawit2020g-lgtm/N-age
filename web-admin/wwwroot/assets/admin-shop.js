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
    ['BankName', 'PromptPayNumber', 'PromptPayName', 'PointsPerBaht', 'MinTopupBaht', 'PromoSeasonName', 'SlipVerifyMode', 'SlipVerifyEndpoint'].forEach((k) => {
      if (sf.elements[k] && d.settings[k] !== undefined && d.settings[k] !== null) sf.elements[k].value = d.settings[k];
    });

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
      tr.appendChild(el('td', 'm-accent-blue', fmt(w.SeasonTopupBaht)));
      tr.appendChild(el('td', '', fmt(w.TotalTopupBaht)));
      wb.appendChild(tr);
    });

    // Mall table
    const mb = $('#admin-mall-table tbody');
    mb.replaceChildren();
    (d.mall || []).forEach((m) => {
      const tr = el('tr');
      tr.appendChild(el('td', '', m.MallId));
      tr.appendChild(el('td', '', m.Category));
      const tdTitle = el('td');
      const wrap = el('div');
      wrap.style.display = 'flex';
      wrap.style.alignItems = 'center';
      wrap.style.gap = '6px';
      (m.items || []).slice(0, 3).forEach((it) => {
        const img = document.createElement('img');
        img.className = 'm-icon-sm';
        img.src = `/api/item-icon/${it.itemId}`;
        img.alt = '';
        wrap.appendChild(img);
      });
      wrap.appendChild(el('span', '', m.Title));
      tdTitle.appendChild(wrap);
      tr.appendChild(tdTitle);
      tr.appendChild(el('td', '', fmt(m.PricePoints)));
      tr.appendChild(el('td', '', fmt(m.SoldCount)));
      const td = el('td');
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
          reason: fd.get('Reason')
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
          addTopupBaht: Number(fd.get('addTopupBaht')),
          reason: fd.get('reason')
        }
      });
      toast(`ปรับยอด ${res.loginId} สำเร็จ (พอยต์คงเหลือ ${fmt(res.balance)})`);
      e.target.reset();
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $('#mall-add-form').addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const items = JSON.parse(fd.get('itemsJson'));
      const res = await api('/api/admin/shop/mall', {
        method: 'POST',
        json: {
          mallId: null,
          category: fd.get('category'),
          title: fd.get('title'),
          description: fd.get('description'),
          badge: fd.get('badge'),
          pricePoints: Number(fd.get('pricePoints')),
          items,
          stockLimit: null,
          enabled: true,
          sortOrder: 100,
          reason: fd.get('reason')
        }
      });
      toast(res.message);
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

  const ALLOWED_TABS = ['topups', 'settings', 'wallets', 'mall', 'tiers'];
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
