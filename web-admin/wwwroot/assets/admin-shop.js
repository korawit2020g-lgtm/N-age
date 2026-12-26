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
    if ($('#kpi-recoveries')) $('#kpi-recoveries').textContent = fmt(d.stats.pendingRecoveries || 0);
    if ($('#kpi-upgrade-breaks')) $('#kpi-upgrade-breaks').textContent = fmt(d.stats.availableUpgradeBreaks || 0);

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
        const bOk = el('button', 'm-btn-teal m-mr-sm', 'อนุมัติ');
        bOk.type = 'button';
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
      const tr = el('tr', 'm-row-click');
      tr.title = 'คลิกเพื่อเลือกบัญชีนี้สำหรับแอดพอยต์';
      tr.addEventListener('click', () => {
        const inp = $('#wallet-adjust-form')?.elements?.loginId;
        if (inp) { inp.value = w.LoginId; inp.focus(); }
      });
      tr.appendChild(el('td', '', w.LoginId));
      tr.appendChild(el('td', 'm-accent-orange', fmt(w.PointsBalance)));
      tr.appendChild(el('td', 'm-accent-teal', fmt(w.OnlinePoints || 0)));
      tr.appendChild(el('td', 'm-accent-gold', fmt(w.EventPoints || 0)));
      const vipActive = w.VipExpiresUtc && new Date(w.VipExpiresUtc) > new Date();
      const tdVip = el('td');
      tdVip.appendChild(el('span', vipActive ? 'm-pill vip' : 'm-pill warn', vipActive ? `VIP (-${w.VipDiscountPct || 0}%)` : '-'));
      tr.appendChild(tdVip);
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
      const wrap = el('div', 'm-admin-item-cell');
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
      const curLabel = String(m.CurrencyType || 'points') === 'online' ? 'OP' : String(m.CurrencyType || 'points') === 'event' ? 'EP' : 'Pt';
      tr.appendChild(el('td', 'm-accent-orange', `${fmt(m.PricePoints)} ${curLabel}`));
      const stockText = m.StockLimit == null
        ? `ขายแล้ว ${fmt(m.SoldCount)} / ไม่จำกัด`
        : `เหลือ ${fmt(Math.max(0, Number(m.StockLimit) - Number(m.SoldCount)))} / ${fmt(m.StockLimit)} (ขาย ${fmt(m.SoldCount)})`;
      tr.appendChild(el('td', '', stockText));
      const tdEn = el('td');
      tdEn.appendChild(el('span', m.Enabled ? 'm-pill ok' : 'm-pill warn', m.Enabled ? 'เปิดขาย' : 'ปิดไว้'));
      tr.appendChild(tdEn);
      const td = el('td');
      const bEdit = el('button', 'm-btn-secondary m-mr-sm', 'แก้ไข');
      bEdit.type = 'button';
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
        tr.appendChild(el('td', '', `+${fmt(rc.BonusPoints)} Pt / +${fmt(rc.BonusOnlinePoints)} OP / +${fmt(rc.BonusEventPoints || 0)} EP`));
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

    // Craft recipes table
    const crb = $('#admin-craft-table tbody');
    if (crb) {
      crb.replaceChildren();
      (d.craftRecipes || []).forEach((r) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', r.RecipeId));
        tr.appendChild(el('td', '', r.Category));
        tr.appendChild(el('td', '', r.Title));
        tr.appendChild(el('td', '', `#${r.ResultItemId} x${r.ResultCount}`));
        tr.appendChild(el('td', '', `${fmt(r.CostPoints)} Pt / ${fmt(r.CostOnlinePoints)} OP / ${fmt(r.CostEventPoints)} EP`));
        tr.appendChild(el('td', '', `${r.SuccessRatePct}%${r.KeepMaterialsOnFail ? ' (คงของ)' : ''}`));
        const tdEn = el('td');
        tdEn.appendChild(el('span', r.Enabled ? 'm-pill ok' : 'm-pill warn', r.Enabled ? 'เปิด' : 'ปิด'));
        tr.appendChild(tdEn);
        const td = el('td');
        const bEdit = el('button', 'm-btn-secondary m-mr-sm', 'แก้ไข');
        bEdit.type = 'button';
        bEdit.addEventListener('click', () => {
          const f = $('#craft-admin-form');
          if (!f) return;
          f.elements.recipeId.value = String(r.RecipeId);
          f.elements.category.value = r.Category;
          f.elements.title.value = r.Title;
          f.elements.description.value = r.Description || '';
          f.elements.resultItemId.value = String(r.ResultItemId);
          f.elements.resultCount.value = String(r.ResultCount);
          f.elements.materialsJson.value = JSON.stringify(r.materials || []);
          f.elements.costPoints.value = String(r.CostPoints || 0);
          f.elements.costOnlinePoints.value = String(r.CostOnlinePoints || 0);
          f.elements.costEventPoints.value = String(r.CostEventPoints || 0);
          f.elements.successRatePct.value = String(r.SuccessRatePct || 100);
          f.elements.sortOrder.value = String(r.SortOrder || 10);
          f.elements.keepMaterialsOnFail.checked = !!r.KeepMaterialsOnFail;
          f.elements.enabled.checked = !!r.Enabled;
          f.scrollIntoView({ behavior: 'smooth', block: 'start' });
        });
        const bDel = el('button', 'm-btn-danger', 'ลบ');
        bDel.type = 'button';
        bDel.addEventListener('click', async () => {
          const reason = prompt(`ยืนยันลบสูตร "${r.Title}"? เหตุผล:`, 'ปรับปรุงสูตรคราฟต์');
          if (!reason) return;
          try {
            await api(`/api/admin/shop/craft/${r.RecipeId}?reason=${encodeURIComponent(reason)}`, { method: 'DELETE' });
            toast('ลบสูตรคราฟต์แล้ว');
            await loadOverview();
          } catch (e) { toast(e.message, true); }
        });
        td.append(bEdit, bDel);
        tr.appendChild(td);
        crb.appendChild(tr);
      });
    }

    // Craft logs table
    const clb = $('#admin-craft-logs-table tbody');
    if (clb) {
      clb.replaceChildren();
      (d.craftLogs || []).forEach((l) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', l.LoginId));
        tr.appendChild(el('td', '', l.CharName));
        tr.appendChild(el('td', '', l.Title));
        const tdRes = el('td');
        tdRes.appendChild(el('span', l.Succeeded ? 'm-pill ok' : 'm-pill err', l.Succeeded ? 'สำเร็จ' : 'ไม่สำเร็จ'));
        tr.appendChild(tdRes);
        tr.appendChild(el('td', '', l.KeptMaterials ? 'คงวัตถุดิบ' : 'หักวัตถุดิบ'));
        tr.appendChild(el('td', 'm-muted', new Date(l.CreatedUtc).toLocaleString('th-TH')));
        clb.appendChild(tr);
      });
    }

    // Missions table
    const msb = $('#admin-missions-table tbody');
    if (msb) {
      msb.replaceChildren();
      (d.missions || []).forEach((m) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', m.MissionId));
        tr.appendChild(el('td', '', m.PeriodType));
        tr.appendChild(el('td', '', m.MissionType));
        tr.appendChild(el('td', '', m.Title));
        tr.appendChild(el('td', '', fmt(m.TargetValue)));
        tr.appendChild(el('td', '', `${fmt(m.RewardPoints)} Pt / ${fmt(m.RewardOnlinePoints)} OP / ${fmt(m.RewardEventPoints)} EP`));
        const tdEn = el('td');
        tdEn.appendChild(el('span', m.Enabled ? 'm-pill ok' : 'm-pill warn', m.Enabled ? 'เปิด' : 'ปิด'));
        tr.appendChild(tdEn);
        const td = el('td');
        const bEdit = el('button', 'm-btn-secondary m-mr-sm', 'แก้ไข');
        bEdit.type = 'button';
        bEdit.addEventListener('click', () => {
          const f = $('#mission-admin-form');
          if (!f) return;
          f.elements.missionId.value = String(m.MissionId);
          f.elements.periodType.value = m.PeriodType;
          f.elements.missionType.value = m.MissionType;
          f.elements.targetNpcPropId.value = m.TargetNpcPropId == null ? '' : String(m.TargetNpcPropId);
          f.elements.targetValue.value = String(m.TargetValue);
          f.elements.title.value = m.Title;
          f.elements.description.value = m.Description || '';
          f.elements.rewardPoints.value = String(m.RewardPoints || 0);
          f.elements.rewardOnlinePoints.value = String(m.RewardOnlinePoints || 0);
          f.elements.rewardEventPoints.value = String(m.RewardEventPoints || 0);
          f.elements.itemsJson.value = JSON.stringify(m.items || []);
          f.elements.sortOrder.value = String(m.SortOrder || 10);
          f.elements.enabled.checked = !!m.Enabled;
          f.scrollIntoView({ behavior: 'smooth', block: 'start' });
        });
        const bDel = el('button', 'm-btn-danger', 'ลบ');
        bDel.type = 'button';
        bDel.addEventListener('click', async () => {
          const reason = prompt(`ยืนยันลบภารกิจ "${m.Title}"? เหตุผล:`, 'ปรับรายการภารกิจ');
          if (!reason) return;
          try {
            await api(`/api/admin/shop/missions/${m.MissionId}?reason=${encodeURIComponent(reason)}`, { method: 'DELETE' });
            toast('ลบภารกิจแล้ว');
            await loadOverview();
          } catch (e) { toast(e.message, true); }
        });
        td.append(bEdit, bDel);
        tr.appendChild(td);
        msb.appendChild(tr);
      });
    }

    // VIP packages table
    const vpb = $('#admin-vip-packages-table tbody');
    if (vpb) {
      vpb.replaceChildren();
      (d.vipPackages || []).forEach((p) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', p.PackageId));
        tr.appendChild(el('td', '', p.Title));
        tr.appendChild(el('td', '', `${p.DurationDays} วัน`));
        tr.appendChild(el('td', '', fmt(p.PricePoints)));
        tr.appendChild(el('td', '', `${p.MallDiscountPct}%`));
        tr.appendChild(el('td', '', `x${p.OnlineMultiplier}`));
        vpb.appendChild(tr);
      });
    }

    // Upgrade-Break Auto-Recovery settings & logs
    const urf = $('#upgrade-recovery-settings-form');
    const urs = d.upgradeRecoverySettings;
    if (urf && urs) {
      urf.elements.enabled.checked = !!urs.enabled;
      urf.elements.retentionDays.value = urs.retentionDays ?? 7;
      urf.elements.minGrade.value = urs.minGrade ?? 1;
      urf.elements.currencyType.value = urs.currencyType || 'points';
      for (let i = 0; i <= 10; i++) {
        if (urf.elements[`feeGrade${i}`]) urf.elements[`feeGrade${i}`].value = urs[`feeGrade${i}`] ?? 0;
      }
    }
    const curLabel = (cur) => cur === 'online' ? 'OP' : (cur === 'event' ? 'EP' : (cur === 'gm_free' ? 'GMฟรี' : 'Pt'));
    const ubb = $('#admin-upgrade-breaks-table tbody');
    if (ubb) {
      ubb.replaceChildren();
      (d.upgradeBreakLogs || []).forEach((b) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', `#${b.BreakId}`));
        const bt = b.BrokenUtc ? new Date(b.BrokenUtc).toLocaleString('th-TH') : '-';
        tr.appendChild(el('td', 'm-muted', bt));
        tr.appendChild(el('td', '', `${b.LoginId} / ${b.CharName}`));
        tr.appendChild(el('td', '', `${b.ItemName} (+${b.UpgradeGrade}) [#${b.ItemId}]`));
        const feeTxt = b.Status === 'recovered'
          ? `${fmt(b.FeeAmount || 0)} ${curLabel(b.FeeCurrency)}`
          : `${fmt(b.CurrentFeeAmount || 0)} ${curLabel(b.CurrentFeeCurrency)}`;
        tr.appendChild(el('td', '', feeTxt));
        const tdSt = el('td');
        const cls = b.Status === 'recovered' ? 'm-pill ok' : (b.Status === 'available' ? 'm-pill warn' : 'm-pill err');
        const stTxt = b.Status === 'recovered' ? `กู้คืนแล้ว (${b.DeliveryMode || '-'})` : (b.Status === 'available' ? 'พร้อมกู้คืน' : 'หมดอายุ/ยกเลิก');
        tdSt.appendChild(el('span', cls, stTxt));
        tr.appendChild(tdSt);
        const tdAct = el('td');
        if (b.Status === 'available') {
          const bGrant = el('button', 'm-btn-teal m-mr-sm', 'กู้ให้ฟรี (เข้าเมล)');
          bGrant.type = 'button';
          bGrant.addEventListener('click', async () => {
            const reason = prompt(`ยืนยัน GM กู้ฟรี "${b.ItemName}" ให้ ${b.CharName}?\nระบุเหตุผล:`, `GM กู้คืนของตีแตกให้ ${b.CharName}`);
            if (!reason) return;
            bGrant.disabled = true;
            try {
              const res = await api(`/api/admin/shop/upgrade-recovery/${b.BreakId}/grant`, { method: 'POST', json: { reason } });
              toast(res.message);
              await loadOverview();
            } catch (e) { toast(e.message, true); bGrant.disabled = false; }
          });
          const bExp = el('button', 'm-btn-danger', 'ยกเลิก');
          bExp.type = 'button';
          bExp.addEventListener('click', async () => {
            const reason = prompt(`เหตุผลที่ยกเลิกรายการ #${b.BreakId}:`, 'ยกเลิกโดยผู้ดูแลระบบ');
            if (!reason) return;
            try {
              const res = await api(`/api/admin/shop/upgrade-recovery/${b.BreakId}/expire`, { method: 'POST', json: { reason } });
              toast(res.message);
              await loadOverview();
            } catch (e) { toast(e.message, true); }
          });
          tdAct.append(bGrant, bExp);
        } else {
          tdAct.textContent = b.RecoveredBy || '-';
        }
        tr.appendChild(tdAct);
        ubb.appendChild(tr);
      });
    }

    // Recovery requests table (1-Click Approve)
    const rqb = $('#admin-recovery-table tbody');
    if (rqb) {
      rqb.replaceChildren();
      (d.recoveryRequests || []).forEach((r) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', `#${r.RequestId}`));
        tr.appendChild(el('td', '', `${r.LoginId} / ${r.CharName}`));
        tr.appendChild(el('td', '', `${r.ItemName} x${r.ItemCount} (#${r.ItemId})`));
        tr.appendChild(el('td', 'm-muted', r.Reason));
        const tdSt = el('td');
        const cls = r.Status === 'approved' ? 'm-pill ok' : r.Status === 'rejected' ? 'm-pill err' : 'm-pill warn';
        tdSt.appendChild(el('span', cls, r.Status));
        tr.appendChild(tdSt);
        const tdAct = el('td');
        if (r.Status === 'pending') {
          const bOk = el('button', 'm-btn-teal m-mr-sm', 'อนุมัติ 1-Click');
          bOk.type = 'button';
          bOk.addEventListener('click', async () => {
            bOk.disabled = true;
            try {
              const res = await api(`/api/admin/shop/recovery/${r.RequestId}/review`, {
                method: 'POST',
                json: { approve: true, reason: `GM อนุมัติกู้คืน ${r.ItemName} x${r.ItemCount} เข้า Inbox` }
              });
              toast(res.message);
              await loadOverview();
            } catch (e) { toast(e.message, true); bOk.disabled = false; }
          });
          const bNo = el('button', 'm-btn-danger', 'ปฏิเสธ');
          bNo.type = 'button';
          bNo.addEventListener('click', async () => {
            const reason = prompt(`เหตุผลที่ปฏิเสธคำขอ #${r.RequestId}:`, 'ไม่พบหลักฐานไอเทมหายใน Snapshot');
            if (!reason) return;
            try {
              const res = await api(`/api/admin/shop/recovery/${r.RequestId}/review`, {
                method: 'POST',
                json: { approve: false, reason }
              });
              toast(res.message);
              await loadOverview();
            } catch (e) { toast(e.message, true); }
          });
          tdAct.append(bOk, bNo);
        } else {
          tdAct.textContent = r.ReviewedBy || '-';
        }
        tr.appendChild(tdAct);
        rqb.appendChild(tr);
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
          deltaEventPoints: Number(fd.get('deltaEventPoints') || 0),
          addTopupBaht: Number(fd.get('addTopupBaht')),
          reason: fd.get('reason')
        }
      });
      toast(`ปรับยอด ${res.loginId} สำเร็จ (Pt ${fmt(res.balance)} / OP ${fmt(res.onlineBalance)} / EP ${fmt(res.eventPoints)})`);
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
      const row = el('div', 'm-bundle-row');
      const img = document.createElement('img');
      img.className = 'm-icon-sm';
      img.src = `/api/item-icon/${itemId}`;
      img.alt = '';
      const txt = el('span', 'm-flex-1', `${it.label || ('Item #' + itemId)} (#${itemId}) x${count}`);
      const rm = el('button', 'm-btn-danger m-btn-xs', '×');
      rm.type = 'button';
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
        const row = el('div', 'm-picker-row');
        const img = document.createElement('img');
        img.className = 'm-icon-sm';
        img.src = `/api/item-icon/${r.ItemID}`;
        img.alt = '';
        const info = el('span', 'm-flex-1', `#${r.ItemID} ${r.ItemName || ''} (max ${r.maxcount ?? 1})`);
        const addBtn = el('button', 'm-btn-teal m-btn-xs', '+ เพิ่ม');
        addBtn.type = 'button';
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
          bonusEventPoints: Number(fd.get('bonusEventPoints') || 0),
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
          bonusEventPoints: Number(fd.get('bonusEventPoints') || 0),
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

  $('#craft-admin-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const materials = JSON.parse(fd.get('materialsJson') || '[]');
      const rawId = (fd.get('recipeId') || '').toString().trim();
      const res = await api('/api/admin/shop/craft', {
        method: 'POST',
        json: {
          recipeId: rawId ? Number(rawId) : null,
          category: fd.get('category'),
          title: fd.get('title'),
          description: fd.get('description') || '',
          resultItemId: Number(fd.get('resultItemId')),
          resultCount: Number(fd.get('resultCount') || 1),
          materials: normalizeBundleItems(Array.isArray(materials) ? materials : []),
          costPoints: Number(fd.get('costPoints') || 0),
          costOnlinePoints: Number(fd.get('costOnlinePoints') || 0),
          costEventPoints: Number(fd.get('costEventPoints') || 0),
          successRatePct: Number(fd.get('successRatePct') || 100),
          keepMaterialsOnFail: !!e.target.elements.keepMaterialsOnFail?.checked,
          enabled: !!e.target.elements.enabled?.checked,
          sortOrder: Number(fd.get('sortOrder') || 10),
          reason: fd.get('reason')
        }
      });
      toast(res.message);
      e.target.reset();
      e.target.elements.recipeId.value = '';
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $('#mission-admin-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const items = JSON.parse(fd.get('itemsJson') || '[]');
      const rawId = (fd.get('missionId') || '').toString().trim();
      const rawNpc = (fd.get('targetNpcPropId') || '').toString().trim();
      const res = await api('/api/admin/shop/missions', {
        method: 'POST',
        json: {
          missionId: rawId ? Number(rawId) : null,
          periodType: fd.get('periodType'),
          missionType: fd.get('missionType'),
          targetNpcPropId: rawNpc ? Number(rawNpc) : null,
          targetValue: Number(fd.get('targetValue') || 1),
          title: fd.get('title'),
          description: fd.get('description') || '',
          rewardPoints: Number(fd.get('rewardPoints') || 0),
          rewardOnlinePoints: Number(fd.get('rewardOnlinePoints') || 0),
          rewardEventPoints: Number(fd.get('rewardEventPoints') || 0),
          items: normalizeBundleItems(Array.isArray(items) ? items : []),
          enabled: !!e.target.elements.enabled?.checked,
          sortOrder: Number(fd.get('sortOrder') || 10),
          reason: fd.get('reason')
        }
      });
      toast(res.message);
      e.target.reset();
      e.target.elements.missionId.value = '';
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $('#admin-vip-grant-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const rawPkg = (fd.get('packageId') || '').toString().trim();
      const res = await api('/api/admin/shop/vip/grant', {
        method: 'POST',
        json: {
          loginId: fd.get('loginId'),
          days: Number(fd.get('days')),
          packageId: rawPkg ? Number(rawPkg) : null,
          reason: fd.get('reason')
        }
      });
      toast(res.message);
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $('#upgrade-recovery-settings-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      const payload = {
        enabled: !!e.target.elements.enabled?.checked,
        retentionDays: Number(fd.get('retentionDays') || 7),
        minGrade: Number(fd.get('minGrade') || 1),
        currencyType: fd.get('currencyType') || 'points',
        reason: fd.get('reason')
      };
      for (let i = 0; i <= 10; i++) payload[`feeGrade${i}`] = Number(fd.get(`feeGrade${i}`) || 0);
      const res = await api('/api/admin/shop/upgrade-recovery/settings', { method: 'PUT', json: payload });
      toast(res.message);
      await loadOverview();
    } catch (err) { toast(err.message, true); }
  });

  $('#btn-sync-upgrade-breaks')?.addEventListener('click', async (e) => {
    const btn = e.currentTarget;
    btn.disabled = true;
    try {
      const res = await api('/api/admin/shop/upgrade-recovery/sync', { method: 'POST' });
      toast(res.message);
      await loadOverview();
    } catch (err) { toast(err.message, true); }
    finally { btn.disabled = false; }
  });

  const ALLOWED_TABS = ['topups', 'settings', 'wallets', 'mall', 'craft', 'missions', 'vip', 'recovery', 'tiers', 'redeem', 'levelrewards', 'bosses'];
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
