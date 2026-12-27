(() => {
  let csrf = '';
  let dash = null;
  let activeCat = 'all';
  let activeCraftCat = 'all';
  let tmwActiveIdPay = '';
  let tmwRemainSec = 0;
  let tmwTimerHandle = null;

  const $ = (s) => document.querySelector(s);
  const $$ = (s) => Array.from(document.querySelectorAll(s));
  const fmt = (n) => Number(n || 0).toLocaleString('th-TH');
  const fmtDate = (iso) => iso ? new Date(iso).toLocaleString('th-TH') : '-';

  function toast(msg, isErr = false) {
    const el = $('#toast');
    el.textContent = msg;
    el.className = 'm-toast ' + (isErr ? 'err' : 'ok');
    el.hidden = false;
    clearTimeout(el._t);
    el._t = setTimeout(() => { el.hidden = true; }, 6000);
  }

  async function ensureCsrf() {
    const r = await fetch('/api/member/csrf', { credentials: 'same-origin' });
    const d = await r.json();
    csrf = d.token;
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
    const data = await r.json().catch(() => ({}));
    if (r.status === 400 && data.code === 'csrf') {
      await ensureCsrf();
      headers['X-CSRF-TOKEN'] = csrf;
      const r2 = await fetch(url, Object.assign({ credentials: 'same-origin', headers }, opts));
      const d2 = await r2.json().catch(() => ({}));
      if (!r2.ok) throw new Error(d2.error || 'คำขอล้มเหลว');
      return d2;
    }
    if (!r.ok) throw new Error(data.error || `เกิดข้อผิดพลาด (${r.status})`);
    return data;
  }

  function el(tag, cls, text) {
    const node = document.createElement(tag);
    if (cls) node.className = cls;
    if (text !== undefined) node.textContent = text;
    return node;
  }

  function renderIconStrip(items) {
    const strip = el('div', 'm-icon-strip');
    (items || []).forEach((it) => {
      const box = el('div', 'm-icon-box');
      box.title = `${it.label || 'ไอเทม'} x${it.count}`;
      const img = document.createElement('img');
      img.src = `/api/item-icon/${it.itemId}`;
      img.alt = it.label || 'ไอเทม';
      img.loading = 'lazy';
      img.addEventListener('error', () => { img.hidden = true; });
      box.appendChild(img);
      if (Number(it.count) > 1) box.appendChild(el('span', 'm-icon-qty', `x${it.count}`));
      strip.appendChild(box);
    });
    return strip;
  }

  function renderBundleList(items) {
    const ul = el('ul', 'm-bundle-ul');
    (items || []).forEach((it) => {
      const li = el('li');
      const img = document.createElement('img');
      img.className = 'm-icon-sm';
      img.src = `/api/item-icon/${it.itemId}`;
      img.alt = '';
      img.loading = 'lazy';
      img.addEventListener('error', () => { img.hidden = true; });
      li.appendChild(img);
      li.appendChild(el('span', '', `${it.label || 'ไอเทม'} x${it.count}`));
      ul.appendChild(li);
    });
    return ul;
  }

  function renderMall() {
    const grid = $('#mall-grid');
    grid.replaceChildren();
    const list = (dash.mall || []).filter((m) => {
      if (activeCat === 'all') return true;
      if (activeCat === 'event_shop') return String(m.CurrencyType || 'points').toLowerCase() === 'event';
      return m.Category === activeCat;
    });
    if (!list.length) {
      grid.appendChild(el('div', 'm-card m-muted', 'ยังไม่มีสินค้าในหมวดนี้'));
      return;
    }
    const vipDisc = dash.vip?.isVip ? Number(dash.vip.vipDiscountPct || 0) : 0;
    list.forEach((m) => {
      const card = el('div', 'm-item-card');
      const top = el('div');
      const head = el('div', 'm-item-head');
      head.appendChild(el('h3', '', m.Title));
      if (m.Badge) head.appendChild(el('span', 'm-tag', m.Badge));
      top.appendChild(head);
      top.appendChild(renderIconStrip(m.items));
      top.appendChild(el('p', 'm-muted', m.Description || ''));
      top.appendChild(renderBundleList(m.items));
      card.appendChild(top);

      const foot = el('div', 'm-item-foot');
      const curType = String(m.CurrencyType || 'points').toLowerCase();
      const isOnlineCur = curType === 'online';
      const isEventCur = curType === 'event';
      const origPrice = Number(m.PricePoints || 0);
      const effPrice = (!isOnlineCur && !isEventCur && vipDisc > 0)
        ? Math.max(1, Math.floor(origPrice * (100 - vipDisc) / 100))
        : origPrice;
      const curLabel = isOnlineCur ? 'OP' : isEventCur ? 'EP' : 'พอยต์';
      const priceBox = el('div', isOnlineCur ? 'm-price m-accent-teal' : isEventCur ? 'm-price m-accent-gold' : 'm-price');
      if (effPrice < origPrice) {
        priceBox.appendChild(el('span', 'm-strike', fmt(origPrice)));
        priceBox.appendChild(document.createTextNode(`${fmt(effPrice)} ${curLabel} (VIP -${vipDisc}%)`));
      } else {
        priceBox.textContent = `${fmt(effPrice)} ${curLabel}`;
      }
      foot.appendChild(priceBox);
      const actions = el('div', 'm-item-actions');
      const btn = el('button', isOnlineCur ? 'm-btn-teal' : 'm-btn-primary', 'ซื้อเลย');
      btn.type = 'button';
      const curBal = isOnlineCur ? Number(dash.wallet.OnlinePoints || 0) : isEventCur ? Number(dash.wallet.EventPoints || 0) : Number(dash.wallet.PointsBalance || 0);
      if (curBal < effPrice) {
        btn.title = isOnlineCur ? 'แต้มออนไลน์ไม่พอ' : isEventCur ? 'แต้ม EP ไม่พอ' : 'พอยต์ไม่พอ กรุณาเติมเงินก่อน';
      }
      btn.addEventListener('click', async () => {
        if (!confirm(`ยืนยันซื้อ "${m.Title}" ราคา ${fmt(effPrice)} ${curLabel}?`)) return;
        btn.disabled = true;
        try {
          const res = await api(`/api/member/mall/${m.MallId}/buy`, { method: 'POST', json: { quantity: 1 } });
          toast(res.message);
          await loadDashboard();
        } catch (e) {
          toast(e.message, true);
        } finally {
          btn.disabled = false;
        }
      });
      const giftBtn = el('button', 'm-btn-secondary', 'ส่งของขวัญ');
      giftBtn.type = 'button';
      giftBtn.addEventListener('click', async () => {
        const friend = prompt(`ระบุชื่อตัวละครเพื่อนที่จะส่ง "${m.Title}" ให้ (${fmt(effPrice)} ${curLabel}):`, '');
        if (!friend || !friend.trim()) return;
        giftBtn.disabled = true;
        try {
          const res = await api(`/api/member/mall/${m.MallId}/buy`, { method: 'POST', json: { quantity: 1, giftCharName: friend.trim() } });
          toast(res.message);
          await loadDashboard();
        } catch (e) {
          toast(e.message, true);
        } finally {
          giftBtn.disabled = false;
        }
      });
      actions.append(btn, giftBtn);
      foot.appendChild(actions);
      card.appendChild(foot);
      grid.appendChild(card);
    });
  }

  function renderTiers() {
    $('#promo-title').textContent = dash.settings.PromoSeasonName || 'โปรโมชั่นเติมเงินสะสม';
    $('#promo-current-baht').textContent = `${fmt(dash.wallet.SeasonTopupBaht)} บาท`;
    const list = $('#tiers-list');
    list.replaceChildren();
    (dash.tiers || []).forEach((t) => {
      const card = el('div', 'm-tier-card' + (t.eligible ? ' eligible' : ''));
      const left = el('div');
      left.appendChild(el('h3', '', `${t.Title} (${fmt(t.ThresholdBaht)} บาท)`));
      left.appendChild(el('p', 'm-muted', t.Description + (t.BonusPoints > 0 ? ` • โบนัส +${fmt(t.BonusPoints)} พอยต์` : '')));
      const prog = el('div', 'm-progress');
      const fill = el('div', 'm-progress-fill');
      fill.style.width = `${t.progressPct || 0}%`;
      prog.appendChild(fill);
      left.appendChild(prog);
      left.appendChild(el('small', 'm-muted', `ความคืบหน้า: ${fmt(dash.wallet.SeasonTopupBaht)} / ${fmt(t.ThresholdBaht)} บาท (${t.progressPct || 0}%)`));
      left.appendChild(renderIconStrip(t.items));
      left.appendChild(renderBundleList(t.items));
      card.appendChild(left);

      const btn = el('button', t.claimed ? 'm-btn-secondary' : t.eligible ? 'm-btn-teal' : 'm-btn-secondary',
        t.claimed ? 'รับแล้ว ✓' : t.eligible ? 'กดรับของรางวัล' : `ขาดอีก ${fmt(Math.max(0, t.ThresholdBaht - dash.wallet.SeasonTopupBaht))} ฿`);
      btn.type = 'button';
      btn.disabled = !t.eligible;
      if (t.eligible) {
        btn.addEventListener('click', async () => {
          btn.disabled = true;
          try {
            const res = await api(`/api/member/tiers/${t.TierId}/claim`, { method: 'POST', json: {} });
            toast(res.message);
            await loadDashboard();
          } catch (e) {
            toast(e.message, true);
            btn.disabled = false;
          }
        });
      }
      card.appendChild(btn);
      list.appendChild(card);
    });
  }

  function renderTopup() {
    const s = dash.settings;
    $('#pp-bank').textContent = s.BankName || '-';
    $('#pp-number').textContent = s.PromptPayNumber || '-';
    $('#pp-name').textContent = s.PromptPayName || '-';
    $('#pp-rate').textContent = `1 บาท = ${fmt(s.PointsPerBaht)} พอยต์`;
    $('#pp-min').textContent = `${fmt(s.MinTopupBaht)} บาท`;
    $('#pp-mode').textContent = s.SlipVerifyMode === 'manual' ? 'แอดมินตรวจสอบสลิป' : `ตรวจสลิปอัตโนมัติ (${s.SlipVerifyMode})`;

    // TMWeasy Auto QR header & settings
    const tmwCard = $('#tmw-auto-card');
    if (tmwCard) {
      tmwCard.hidden = s.TmwEnabled === false || s.TmwEnabled === 0;
      $('#tmw-rate-pill').textContent = `1 บาท = ${fmt(s.PointsPerBaht)} พอยต์`;
      $('#tmw-dummy-pill').hidden = !s.TmwDummyMode;
      const accName = s.TmwPromptPayName || s.PromptPayName || '-';
      const accNo = s.TmwPromptPayNo || s.PromptPayNumber || '';
      $('#tmw-acc-name').textContent = accNo ? `ชื่อบัญชี: ${accName} (${accNo})` : `ชื่อบัญชี: ${accName}`;
      const minB = Number(s.MinTopupBaht || 50);
      const amtInp = $('#tmw-amount-input');
      if (amtInp) amtInp.min = String(minB);
      updateTmwPreview();
    }

    const tb = $('#topup-history tbody');
    tb.replaceChildren();
    (dash.topups || []).forEach((o) => {
      const tr = el('tr');
      tr.appendChild(el('td', 'm-mono', o.OrderId));
      tr.appendChild(el('td', '', fmt(o.AmountBaht)));
      tr.appendChild(el('td', '', `+${fmt(o.PointsAwarded)}`));
      const stLabel = o.Status === 'approved' ? 'อนุมัติแล้ว' : o.Status === 'rejected' ? 'ปฏิเสธ' : 'รอตรวจสอบ';
      const stCls = o.Status === 'approved' ? 'm-pill ok' : o.Status === 'rejected' ? 'm-pill err' : 'm-pill warn';
      const tdSt = el('td'); tdSt.appendChild(el('span', stCls, stLabel)); tr.appendChild(tdSt);
      tr.appendChild(el('td', 'm-muted', o.Note || '-'));
      tr.appendChild(el('td', 'm-muted', fmtDate(o.CreatedUtc)));
      tb.appendChild(tr);
    });

    const lb = $('#ledger-history tbody');
    lb.replaceChildren();
    (dash.ledger || []).forEach((x) => {
      const tr = el('tr');
      tr.appendChild(el('td', '', x.Kind));
      const d = Number(x.DeltaPoints);
      tr.appendChild(el('td', d >= 0 ? 'm-accent-blue' : 'm-accent-orange', (d >= 0 ? '+' : '') + fmt(d)));
      tr.appendChild(el('td', '', fmt(x.BalanceAfter)));
      tr.appendChild(el('td', 'm-muted', x.Note));
      tr.appendChild(el('td', 'm-muted', fmtDate(x.CreatedUtc)));
      lb.appendChild(tr);
    });
  }

  function renderInbox() {
    const sel = $('#deliver-char-select');
    const prev = sel.value;
    sel.replaceChildren();
    const chars = dash.characters || [];
    if (!chars.length) {
      sel.appendChild(el('option', '', 'ยังไม่มีตัวละคร (กรุณาสร้างตัวละครในเกมก่อน)'));
    } else {
      chars.forEach((c) => {
        const opt = el('option', '', `${c.charName} (Lv.${c.Lv})`);
        opt.value = c.charPropID;
        sel.appendChild(opt);
      });
      if (prev && Array.from(sel.options).some((o) => o.value === prev)) sel.value = prev;
    }

    const pendingCount = (dash.inbox || []).filter((i) => i.Status === 'pending').length;
    const badge = $('#inbox-badge');
    badge.textContent = pendingCount;
    badge.hidden = pendingCount === 0;

    const list = $('#inbox-list');
    list.replaceChildren();
    if (!(dash.inbox || []).length) {
      list.appendChild(el('div', 'm-card m-muted', 'ยังไม่มีรายการในกล่องของขวัญ'));
      return;
    }
    dash.inbox.forEach((item) => {
      const card = el('div', 'm-inbox-card');
      const left = el('div');
      left.appendChild(el('h3', '', `#${item.InboxId} • ${item.Title}`));
      left.appendChild(renderBundleList(item.items));
      if (item.Status === 'delivered') {
        left.appendChild(el('p', 'm-muted', `ส่งเข้าคลังของ ${item.TargetCharName} แล้วเมื่อ ${fmtDate(item.DeliveredUtc)} — ${item.DeliverySummary || ''}`));
      }
      card.appendChild(left);

      if (item.Status === 'pending') {
        const btn = el('button', 'm-btn-blue', 'ส่งเข้าตัวทันที / คลัง');
        btn.type = 'button';
        btn.disabled = !chars.length;
        btn.addEventListener('click', async () => {
          const cid = Number(sel.value);
          if (!cid) return;
          const cname = sel.options[sel.selectedIndex]?.textContent || 'ตัวละครที่เลือก';
          if (!confirm(`ยืนยันส่ง "${item.Title}" ให้ตัวละคร ${cname}?\n• หากกำลังออนไลน์อยู่ จะส่งเข้ากล่องรับของออนไลน์ทันที (รับในเกมได้โดยไม่ต้องออกเกม)\n• หากออฟไลน์อยู่ จะส่งเข้าคลังส่วนตัว (Warehouse) อัตโนมัติ`)) return;
          btn.disabled = true;
          try {
            const res = await api(`/api/member/inbox/${item.InboxId}/deliver`, { method: 'POST', json: { charPropId: cid } });
            toast(res.message);
            await loadDashboard();
          } catch (e) {
            toast(e.message, true);
            btn.disabled = false;
          }
        });
        card.appendChild(btn);
      } else {
        card.appendChild(el('span', 'm-pill ok', 'ส่งแล้ว ✓'));
      }
      list.appendChild(card);
    });
  }

  function renderRewards() {
    const chkOp = Number(dash.settings.DailyCheckinOnlinePoints || 20);
    const streak = Number(dash.wallet.DailyCheckinStreak || 0);
    const checked = !!dash.wallet.CheckedInToday;
    const chkInfo = $('#checkin-info');
    if (chkInfo) chkInfo.textContent = `ล็อกอินกดรับ +${fmt(chkOp)} แต้มออนไลน์ (OP) ฟรีได้ทุกวัน (รีเซ็ตเที่ยงคืนเวลาไทย)`;
    if ($('#checkin-streak')) $('#checkin-streak').textContent = fmt(streak);
    const chkBtn = $('#btn-daily-checkin');
    if (chkBtn) {
      chkBtn.disabled = checked;
      chkBtn.textContent = checked ? 'เช็คอินวันนี้แล้ว ✓' : `รับรางวัลเช็คอิน (+${fmt(chkOp)} OP)`;
    }

    const sel = $('#reward-char-select');
    const prev = sel?.value;
    const chars = dash.characters || [];
    if (sel) {
      sel.replaceChildren();
      if (!chars.length) sel.appendChild(el('option', '', 'ยังไม่มีตัวละคร'));
      else {
        chars.forEach((c) => {
          const opt = el('option', '', `${c.charName} (Lv.${c.Lv})`);
          opt.value = c.charPropID;
          sel.appendChild(opt);
        });
        if (prev && Array.from(sel.options).some((o) => o.value === prev)) sel.value = prev;
      }
    }

    const sheroList = $('#shero-promo-list');
    if (sheroList) {
      sheroList.replaceChildren();
      if (!chars.length) {
        sheroList.appendChild(el('p', 'm-muted', 'ยังไม่มีตัวละคร'));
      } else {
        chars.forEach((c) => {
          const heroTier = Number(c.hero || 0);
          const lv = Number(c.Lv || 0);
          const money = Number(c.money || 0);
          const isSHero = heroTier >= 2;
          const canTry = !isSHero && heroTier >= 1 && lv >= 180 && money >= 50000000;
          const badge = isSHero ? ' [S-HERO ✦]' : (heroTier === 1 ? ' [HERO]' : ' [Normal]');
          const card = el('div', 'm-tier-card' + (canTry ? ' eligible' : ''));
          const left = el('div');
          left.appendChild(el('h3', '', `${c.charName}${badge}`));
          left.appendChild(el('p', 'm-muted', `Lv.${lv} • Zenni: ${fmt(money)} • ${isSHero ? 'สวมใส่อุปกรณ์ S-Hero ได้ครบทุกชิ้นแล้ว' : (heroTier < 1 ? 'ต้องเป็น Hero ก่อน' : (lv < 180 ? 'ต้องถึง Lv.180' : (money < 50000000 ? 'ต้องมีเงิน 50,000,000 Zenni' : 'พร้อมเลื่อนขั้น (กรุณาออกจากเกมก่อนกด)')))}`));
          card.appendChild(left);
          const btn = el('button', isSHero ? 'm-btn-secondary' : (canTry ? 'm-btn-teal' : 'm-btn-secondary'),
            isSHero ? 'เป็น S-Hero แล้ว ✓' : 'เลื่อนขั้น S-Hero');
          btn.type = 'button';
          btn.disabled = isSHero || !canTry;
          if (!isSHero && canTry) {
            btn.addEventListener('click', async () => {
              btn.disabled = true;
              try {
                const res = await api('/api/member/promote-shero', { method: 'POST', json: { charPropId: Number(c.charPropID) } });
                toast(res.message);
                await loadDashboard();
              } catch (e) {
                toast(e.message, true);
                btn.disabled = false;
              }
            });
          }
          card.appendChild(btn);
          sheroList.appendChild(card);
        });
      }
    }

    const list = $('#level-rewards-list');
    if (!list) return;
    list.replaceChildren();
    (dash.levelRewards || []).forEach((lr) => {
      const card = el('div', 'm-tier-card' + (lr.eligible ? ' eligible' : ''));
      const left = el('div');
      left.appendChild(el('h3', '', lr.title));
      const bonusTxt = [
        lr.bonusPoints > 0 ? `+${fmt(lr.bonusPoints)} พอยต์` : '',
        lr.bonusOnlinePoints > 0 ? `+${fmt(lr.bonusOnlinePoints)} OP` : ''
      ].filter(Boolean).join(' • ');
      left.appendChild(el('p', 'm-muted', lr.description + (bonusTxt ? ` (${bonusTxt})` : '')));
      if (lr.items && lr.items.length) {
        left.appendChild(renderIconStrip(lr.items));
        left.appendChild(renderBundleList(lr.items));
      }
      card.appendChild(left);

      const btn = el('button', lr.claimed ? 'm-btn-secondary' : lr.eligible ? 'm-btn-teal' : 'm-btn-secondary',
        lr.claimed ? 'รับแล้ว ✓' : lr.eligible ? 'กดรับรางวัล' : `ต้องถึง Lv.${lr.requiredLevel}`);
      btn.type = 'button';
      btn.disabled = !lr.eligible || !chars.length;
      if (lr.eligible && chars.length) {
        btn.addEventListener('click', async () => {
          const cid = Number(sel?.value || chars[0].charPropID);
          btn.disabled = true;
          try {
            const res = await api(`/api/member/level-rewards/${lr.rewardId}/claim`, { method: 'POST', json: { charPropId: cid } });
            toast(res.message);
            await loadDashboard();
          } catch (e) {
            toast(e.message, true);
            btn.disabled = false;
          }
        });
      }
      card.appendChild(btn);
      list.appendChild(card);
    });
  }

  function populateCharSelect(sel, chars) {
    if (!sel) return;
    const prev = sel.value;
    sel.replaceChildren();
    if (!chars.length) {
      sel.appendChild(el('option', '', 'ยังไม่มีตัวละคร'));
    } else {
      chars.forEach((c) => {
        const opt = el('option', '', `${c.charName} (Lv.${c.Lv})`);
        opt.value = c.charPropID;
        sel.appendChild(opt);
      });
      if (prev && Array.from(sel.options).some((o) => o.value === prev)) sel.value = prev;
    }
  }

  function renderCraft() {
    const chars = dash.characters || [];
    const sel = $('#craft-char-select');
    populateCharSelect(sel, chars);

    const grid = $('#craft-grid');
    if (grid) {
      grid.replaceChildren();
      const list = (dash.craftRecipes || []).filter((r) => activeCraftCat === 'all' || r.category === activeCraftCat);
      if (!list.length) {
        grid.appendChild(el('div', 'm-card m-muted', 'ยังไม่มีสูตรคราฟต์ในหมวดนี้'));
      } else {
        list.forEach((r) => {
          const card = el('div', 'm-item-card');
          const top = el('div');
          const head = el('div', 'm-item-head');
          head.appendChild(el('h3', '', r.title));
          head.appendChild(el('span', 'm-tag', `${r.successRatePct}%${r.keepMaterialsOnFail ? ' • ไม่หาย' : ''}`));
          top.appendChild(head);
          top.appendChild(renderIconStrip([{ itemId: r.resultItemId, count: r.resultCount, label: r.resultItemName }]));
          top.appendChild(el('p', 'm-muted', r.description || ''));
          top.appendChild(el('small', 'm-muted', 'วัตถุดิบที่ต้องใช้:'));
          top.appendChild(renderBundleList(r.materials || []));
          card.appendChild(top);

          const foot = el('div', 'm-item-foot');
          const fees = [
            r.costPoints > 0 ? `${fmt(r.costPoints)} Pt` : '',
            r.costOnlinePoints > 0 ? `${fmt(r.costOnlinePoints)} OP` : '',
            r.costEventPoints > 0 ? `${fmt(r.costEventPoints)} EP` : ''
          ].filter(Boolean).join(' + ') || 'ฟรีค่าธรรมเนียม';
          foot.appendChild(el('div', 'm-price', fees));
          const btn = el('button', 'm-btn-primary', 'คราฟต์เลย');
          btn.type = 'button';
          btn.disabled = !chars.length;
          btn.addEventListener('click', async () => {
            const cid = Number(sel?.value || 0);
            if (!cid) return;
            const useWh = !!$('#craft-use-wh')?.checked;
            if (!confirm(`ยืนยันคราฟต์ "${r.title}" (โอกาสสำเร็จ ${r.successRatePct}%)?`)) return;
            btn.disabled = true;
            try {
              const res = await api('/api/member/craft', {
                method: 'POST',
                json: { recipeId: r.recipeId, charPropId: cid, useWarehouseMaterials: useWh }
              });
              toast(res.message, !res.succeeded);
              await loadDashboard();
            } catch (e) {
              toast(e.message, true);
            } finally {
              btn.disabled = false;
            }
          });
          foot.appendChild(btn);
          card.appendChild(foot);
          grid.appendChild(card);
        });
      }
    }

    const cb = $('#craft-logs-table tbody');
    if (cb) {
      cb.replaceChildren();
      (dash.craftLogs || []).forEach((l) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', l.Title));
        tr.appendChild(el('td', '', l.CharName));
        const tdRes = el('td');
        tdRes.appendChild(el('span', l.Succeeded ? 'm-pill ok' : 'm-pill warn', l.Succeeded ? 'สำเร็จ' : (l.KeptMaterials ? 'ไม่ติด (ของอยู่ครบ)' : 'ล้มเหลว')));
        tr.appendChild(tdRes);
        tr.appendChild(el('td', 'm-muted', l.DeliveryMode || '-'));
        tr.appendChild(el('td', 'm-muted', fmtDate(l.CreatedUtc)));
        cb.appendChild(tr);
      });
    }
  }

  function renderMissions() {
    const list = $('#missions-list');
    if (!list) return;
    list.replaceChildren();
    const missions = dash.missions || [];
    if (!missions.length) {
      list.appendChild(el('div', 'm-card m-muted', 'ยังไม่มีภารกิจที่เปิดใช้งาน'));
      return;
    }
    missions.forEach((m) => {
      const card = el('div', 'm-tier-card' + (m.eligible ? ' eligible' : ''));
      const left = el('div');
      const periodTag = m.periodType === 'weekly' ? '[รายสัปดาห์]' : '[รายวัน]';
      left.appendChild(el('h3', '', `${periodTag} ${m.title}`));
      const rewTxt = [
        m.rewardPoints > 0 ? `+${fmt(m.rewardPoints)} Pt` : '',
        m.rewardOnlinePoints > 0 ? `+${fmt(m.rewardOnlinePoints)} OP` : '',
        m.rewardEventPoints > 0 ? `+${fmt(m.rewardEventPoints)} EP` : ''
      ].filter(Boolean).join(' • ');
      left.appendChild(el('p', 'm-muted', (m.description || '') + (rewTxt ? ` (${rewTxt})` : '')));
      const pct = Math.min(100, Math.round((Number(m.progress || 0) * 100) / Math.max(1, Number(m.targetValue || 1))));
      const prog = el('div', 'm-progress');
      const fill = el('div', 'm-progress-fill');
      fill.style.width = `${pct}%`;
      prog.appendChild(fill);
      left.appendChild(prog);
      left.appendChild(el('small', 'm-muted', `ความคืบหน้า: ${fmt(m.progress)} / ${fmt(m.targetValue)} (${m.periodKey})`));
      if (m.items && m.items.length) left.appendChild(renderBundleList(m.items));
      card.appendChild(left);

      const btn = el('button', m.claimed ? 'm-btn-secondary' : m.eligible ? 'm-btn-teal' : 'm-btn-secondary',
        m.claimed ? 'รับแล้ว ✓' : m.eligible ? 'กดรับรางวัล' : 'ยังไม่ครบเงื่อนไข');
      btn.type = 'button';
      btn.disabled = !m.eligible;
      if (m.eligible) {
        btn.addEventListener('click', async () => {
          btn.disabled = true;
          try {
            const res = await api(`/api/member/missions/${m.missionId}/claim`, { method: 'POST', json: {} });
            toast(res.message);
            await loadDashboard();
          } catch (e) {
            toast(e.message, true);
            btn.disabled = false;
          }
        });
      }
      card.appendChild(btn);
      list.appendChild(card);
    });
  }

  function renderVip() {
    const vip = dash.vip || {};
    const statusTxt = $('#vip-status-text');
    if (statusTxt) {
      statusTxt.textContent = vip.isVip
        ? `สถานะ VIP เปิดใช้งานอยู่ • เหลือ ${fmt(vip.vipDaysRemaining)} วัน (หมดอายุ ${fmtDate(vip.vipExpiresUtc)}) • แต้มออนไลน์ x${vip.vipOnlineMultiplier} • ส่วนลดเว็บมอลล์ ${vip.vipDiscountPct}% • โบนัสเช็คอิน +${fmt(vip.vipCheckinBonusOp)} OP / +${fmt(vip.vipCheckinBonusEp)} EP`
        : 'ยังไม่ได้เป็นสมาชิก VIP — สมัครแพ็กเกจด้านล่างเพื่อรับแต้มออนไลน์ x2, โบนัสเช็คอิน, ส่วนลดเว็บมอลล์ และป้าย [VIP] บน Ranking';
    }
    const grid = $('#vip-packages-list');
    if (!grid) return;
    grid.replaceChildren();
    (dash.vipPackages || []).forEach((p) => {
      const card = el('div', 'm-item-card');
      const top = el('div');
      const head = el('div', 'm-item-head');
      head.appendChild(el('h3', '', p.title));
      head.appendChild(el('span', 'm-tag', `${p.durationDays} วัน`));
      top.appendChild(head);
      top.appendChild(el('p', 'm-muted', p.description || ''));
      const ul = el('ul', 'm-bundle-ul');
      [
        `แต้มออนไลน์ x${p.onlineMultiplier}`,
        `ส่วนลดเว็บมอลล์ ${p.mallDiscountPct}%`,
        `โบนัสเช็คอิน +${fmt(p.checkinBonusOp)} OP / +${fmt(p.checkinBonusEp)} EP`,
        'ป้าย [VIP] บนอันดับ Ranking'
      ].forEach((txt) => {
        const li = el('li');
        li.textContent = txt;
        ul.appendChild(li);
      });
      top.appendChild(ul);
      card.appendChild(top);

      const foot = el('div', 'm-item-foot');
      foot.appendChild(el('div', 'm-price', `${fmt(p.pricePoints)} พอยต์`));
      const btn = el('button', 'm-btn-primary', vip.isVip ? 'ต่ออายุ VIP' : 'สมัคร VIP');
      btn.type = 'button';
      btn.addEventListener('click', async () => {
        if (!confirm(`ยืนยันซื้อ "${p.title}" ราคา ${fmt(p.pricePoints)} พอยต์?`)) return;
        btn.disabled = true;
        try {
          const res = await api(`/api/member/vip/${p.packageId}/buy`, { method: 'POST', json: {} });
          toast(res.message);
          await loadDashboard();
        } catch (e) {
          toast(e.message, true);
        } finally {
          btn.disabled = false;
        }
      });
      foot.appendChild(btn);
      card.appendChild(foot);
      grid.appendChild(card);
    });
  }

  function renderOffice() {
    const chars = dash.characters || [];
    populateCharSelect($('#office-char-select'), chars);
    loadUpgradeBreaks();

    const tb = $('#recover-requests-table tbody');
    if (tb) {
      tb.replaceChildren();
      (dash.recoveryRequests || []).forEach((r) => {
        const tr = el('tr');
        tr.appendChild(el('td', '', `#${r.RequestId}`));
        tr.appendChild(el('td', '', r.CharName));
        tr.appendChild(el('td', '', `${r.ItemName} x${r.ItemCount} (#${r.ItemId})`));
        tr.appendChild(el('td', 'm-muted', r.Reason));
        const tdSt = el('td');
        const cls = r.Status === 'approved' ? 'm-pill ok' : r.Status === 'rejected' ? 'm-pill err' : 'm-pill warn';
        const lbl = r.Status === 'approved' ? 'อนุมัติแล้ว' : r.Status === 'rejected' ? 'ปฏิเสธ' : 'รออนุมัติ';
        tdSt.appendChild(el('span', cls, lbl));
        tr.appendChild(tdSt);
        tr.appendChild(el('td', 'm-muted', r.AdminNote || '-'));
        tb.appendChild(tr);
      });
    }
  }

  async function loadOfficeWarehouse() {
    const cid = Number($('#office-char-select')?.value || 0);
    const grid = $('#office-slots-grid');
    if (!cid || !grid) return;
    grid.replaceChildren(el('div', 'm-muted', 'กำลังโหลดคลังส่วนตัว...'));
    try {
      const d = await api(`/api/member/office/${cid}`);
      grid.replaceChildren();
      (d.slots || []).forEach((s) => {
        const card = el('div', 'm-slot-card' + (s.empty ? ' empty' : ''));
        const info = el('div', 'm-slot-info');
        if (!s.empty) {
          const img = document.createElement('img');
          img.className = 'm-icon-sm';
          img.src = `/api/item-icon/${s.itemId}`;
          img.alt = '';
          card.appendChild(img);
          info.appendChild(el('div', 'm-slot-name', `${s.name} x${s.count}`));
          info.appendChild(el('div', 'm-slot-meta', `ช่อง ${s.slot + 1} • #${s.itemId} • Dur ${s.durability}`));
        } else {
          info.appendChild(el('div', 'm-slot-name', `ช่อง ${s.slot + 1} (ว่าง)`));
        }
        card.appendChild(info);
        grid.appendChild(card);
      });
    } catch (e) {
      grid.replaceChildren(el('div', 'm-muted', e.message));
    }
  }

  async function loadUpgradeBreaks() {
    const list = $('#upgrade-breaks-list');
    const meta = $('#upgrade-breaks-meta');
    if (!list) return;
    list.replaceChildren(el('div', 'm-muted', 'กำลังโหลดรายการไอเทมตีแตก...'));
    const curLabel = (cur) => cur === 'online' ? 'OP' : (cur === 'event' ? 'EP' : 'Pt');
    try {
      const d = await api('/api/member/upgrade-recovery');
      if (meta) {
        meta.textContent = d.enabled
          ? `เก็บประวัติย้อนหลัง ${d.retentionDays} วัน • ระดับขั้นต่ำ +${d.minGrade} • ใช้ ${curLabel(d.currencyType)} ในการกู้คืน (ส่งเข้าเมลเกมทันที)`
          : 'ระบบกู้คืนของตีแตกปิดใช้งานชั่วคราว';
      }
      list.replaceChildren();
      const items = d.breaks || [];
      if (!items.length) {
        list.appendChild(el('div', 'm-muted', 'ยังไม่มีรายการไอเทมตีแตกของบัญชีนี้ในช่วงเวลาที่กำหนด'));
        return;
      }
      items.forEach((b) => {
        const row = el('div', 'm-picker-row');
        const img = document.createElement('img');
        img.className = 'm-icon-sm';
        img.src = `/api/item-icon/${b.itemId}`;
        img.alt = '';
        const info = el('div', 'm-flex-1');
        const titleLine = el('div', '', `${b.itemName} (+${b.upgradeGrade})`);
        const subText = b.status === 'recovered'
          ? `ตัวละคร: ${b.charName} • กู้คืนแล้ว (${b.deliveryMode === 'online_mail' ? 'ส่งเข้าเมลแล้ว' : 'เข้ากล่องของขวัญ'})`
          : b.status === 'expired'
            ? `ตัวละคร: ${b.charName} • หมดอายุแล้ว`
            : `ตัวละคร: ${b.charName} • เหลือ ${b.remainingHours} ชม. • ค่ากู้ ${fmt(b.feeAmount)} ${curLabel(b.feeCurrency)}`;
        info.append(titleLine, el('div', 'm-muted', subText));
        row.append(img, info);

        if (b.canRecover) {
          const btn = el('button', 'm-btn-primary m-btn-xs', `กู้คืน (${fmt(b.feeAmount)} ${curLabel(b.feeCurrency)})`);
          btn.type = 'button';
          btn.addEventListener('click', async () => {
            const cid = Number($('#office-char-select')?.value || 0) || b.charPropId || null;
            if (!confirm(`ยืนยันกู้คืน "${b.itemName}" (+${b.upgradeGrade}) โดยใช้ ${fmt(b.feeAmount)} ${curLabel(b.feeCurrency)}?`)) return;
            btn.disabled = true;
            try {
              const res = await api(`/api/member/upgrade-recovery/${b.breakId}/recover`, {
                method: 'POST',
                json: { charPropId: cid }
              });
              toast(res.message);
              await loadDashboard();
            } catch (e) {
              toast(e.message, true);
              btn.disabled = false;
            }
          });
          row.appendChild(btn);
        } else {
          const cls = b.status === 'recovered' ? 'm-pill ok' : 'm-pill err';
          const lbl = b.status === 'recovered' ? 'กู้คืนแล้ว' : (b.status === 'expired' ? 'หมดอายุ' : 'ไม่เข้าเงื่อนไข');
          row.appendChild(el('span', cls, lbl));
        }
        list.appendChild(row);
      });
    } catch (e) {
      list.replaceChildren(el('div', 'm-muted', e.message));
    }
  }

  async function loadRecoverCandidates() {
    const cid = Number($('#office-char-select')?.value || 0);
    const list = $('#recover-candidates-list');
    if (!cid || !list) return;
    list.replaceChildren(el('div', 'm-muted', 'กำลังโหลด Snapshot...'));
    try {
      const d = await api(`/api/member/recover/candidates?charPropId=${cid}`);
      list.replaceChildren();
      if (!(d.candidates || []).length) {
        list.appendChild(el('div', 'm-muted', 'ไม่พบ Snapshot สำรองของตัวละครนี้ (กรอก ItemID ด้านซ้ายได้)'));
        return;
      }
      (d.candidates || []).slice(0, 40).forEach((c) => {
        const row = el('div', 'm-picker-row');
        const img = document.createElement('img');
        img.className = 'm-icon-sm';
        img.src = `/api/item-icon/${c.itemId}`;
        img.alt = '';
        const txt = el('span', 'm-flex-1', `${c.itemName} (#${c.itemId}) x${c.count} • ${c.area}`);
        const pick = el('button', 'm-btn-teal m-btn-xs', 'เลือก');
        pick.type = 'button';
        pick.addEventListener('click', () => {
          $('#recover-backup-id').value = c.backupId || '';
          $('#recover-item-id').value = String(c.itemId);
          $('#recover-item-count').value = String(c.count);
        });
        row.append(img, txt, pick);
        list.appendChild(row);
      });
    } catch (e) {
      list.replaceChildren(el('div', 'm-muted', e.message));
    }
  }

  async function loadDashboard() {
    dash = await api('/api/member/dashboard');
    $('#login-view').hidden = true;
    $('#dashboard-view').hidden = false;
    $('#btn-logout').hidden = false;

    const login = dash.wallet.LoginId;
    $('#user-login').textContent = login;
    $('#user-avatar').textContent = (login || 'N')[0].toUpperCase();
    $('#season-label').textContent = dash.settings.PromoSeasonName || '';
    $('#stat-points').textContent = fmt(dash.wallet.PointsBalance);
    if ($('#stat-online-points')) $('#stat-online-points').textContent = fmt(dash.wallet.OnlinePoints || 0);
    if ($('#stat-event-points')) $('#stat-event-points').textContent = fmt(dash.wallet.EventPoints || 0);
    $('#stat-season').textContent = fmt(dash.wallet.SeasonTopupBaht);
    $('#stat-total').textContent = fmt(dash.wallet.TotalTopupBaht);

    const vb = $('#vip-badge');
    if (vb) {
      if (dash.vip?.isVip) {
        vb.textContent = `VIP (${fmt(dash.vip.vipDaysRemaining)} วัน)`;
        vb.hidden = false;
      } else {
        vb.hidden = true;
      }
    }

    const ob = $('#online-badge');
    if (dash.accountOnline) {
      ob.textContent = 'กำลังออนไลน์ในเกม (ออกเกมก่อนรับของ)';
      ob.className = 'm-pill warn';
    } else {
      ob.textContent = 'ออฟไลน์ • พร้อมส่งของเข้าคลัง';
      ob.className = 'm-pill ok';
    }

    renderMall();
    renderCraft();
    renderMissions();
    renderVip();
    renderOffice();
    renderRewards();
    renderTiers();
    renderTopup();
    renderInbox();
  }

  // Event bindings
  $('#member-login-form').addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(e.target);
    try {
      await ensureCsrf();
      await api('/api/member/login', { method: 'POST', json: { login: fd.get('login'), password: fd.get('password') } });
      toast('เข้าสู่ระบบสมาชิกสำเร็จ');
      await loadDashboard();
    } catch (err) {
      toast(err.message, true);
    }
  });

  $('#btn-logout').addEventListener('click', async () => {
    try { await api('/api/member/logout', { method: 'POST', json: {} }); } catch {}
    dash = null;
    $('#dashboard-view').hidden = true;
    $('#login-view').hidden = false;
    $('#btn-logout').hidden = true;
    toast('ออกจากระบบแล้ว');
  });

  $('#btn-daily-checkin')?.addEventListener('click', async () => {
    const btn = $('#btn-daily-checkin');
    btn.disabled = true;
    try {
      const res = await api('/api/member/daily-checkin', { method: 'POST', json: {} });
      toast(res.message);
      await loadDashboard();
    } catch (e) {
      toast(e.message, true);
      btn.disabled = false;
    }
  });

  $('#redeem-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const code = (e.target.elements.code?.value || '').trim();
    if (!code) return;
    const btn = e.target.querySelector('button[type="submit"]');
    if (btn) btn.disabled = true;
    try {
      const res = await api('/api/member/redeem', { method: 'POST', json: { code } });
      toast(res.message);
      e.target.reset();
      await loadDashboard();
    } catch (err) {
      toast(err.message, true);
    } finally {
      if (btn) btn.disabled = false;
    }
  });

  $$('#member-tabs button').forEach((btn) => {
    btn.addEventListener('click', () => {
      $$('#member-tabs button').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
      const tab = btn.dataset.tab;
      $$('.m-tab-panel').forEach((p) => { p.hidden = p.id !== `tab-${tab}`; });
    });
  });

  $$('#mall-filters button').forEach((btn) => {
    btn.addEventListener('click', () => {
      $$('#mall-filters button').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
      activeCat = btn.dataset.cat;
      if (dash) renderMall();
    });
  });

  $$('#craft-filters button').forEach((btn) => {
    btn.addEventListener('click', () => {
      $$('#craft-filters button').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
      activeCraftCat = btn.dataset.cat;
      if (dash) renderCraft();
    });
  });

  $('#btn-office-load')?.addEventListener('click', loadOfficeWarehouse);
  $('#btn-upgrade-breaks-load')?.addEventListener('click', loadUpgradeBreaks);
  $('#btn-recover-load')?.addEventListener('click', loadRecoverCandidates);

  $('#recover-form')?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const cid = Number($('#office-char-select')?.value || 0);
    if (!cid) { toast('กรุณาเลือกตัวละครก่อน', true); return; }
    const fd = new FormData(e.target);
    const btn = e.target.querySelector('button[type="submit"]');
    if (btn) btn.disabled = true;
    try {
      const res = await api('/api/member/recover', {
        method: 'POST',
        json: {
          charPropId: cid,
          backupId: (fd.get('backupId') || '').toString().trim() || null,
          itemId: Number(fd.get('itemId')),
          itemCount: Number(fd.get('itemCount')),
          reason: fd.get('reason')
        }
      });
      toast(res.message);
      e.target.reset();
      $('#recover-item-count').value = '1';
      await loadDashboard();
    } catch (err) {
      toast(err.message, true);
    } finally {
      if (btn) btn.disabled = false;
    }
  });

  $$('#amount-presets button').forEach((btn) => {
    btn.addEventListener('click', () => {
      $('#topup-amount').value = btn.dataset.amt;
      updatePointPreview();
    });
  });

  function updatePointPreview() {
    const amt = Number($('#topup-amount').value || 0);
    const rate = dash ? Number(dash.settings.PointsPerBaht || 10) : 10;
    $('#topup-preview-pts').textContent = amt > 0 ? `จะได้รับประมาณ ${fmt(amt * rate)} พอยต์ (+สะสม ${fmt(amt)} บาท)` : '';
  }
  $('#topup-amount').addEventListener('input', updatePointPreview);

  function updateTmwPreview() {
    const inp = $('#tmw-amount-input');
    const out = $('#tmw-preview-pts');
    if (!inp || !out) return;
    const amt = Math.floor(Number(inp.value || 0));
    const rate = dash ? Number(dash.settings.PointsPerBaht || 10) : 10;
    out.textContent = amt > 0 ? `จะได้รับทันที ${fmt(amt * rate)} พอยต์ (+สะสมโปรโมชั่น ${fmt(amt)} บาท)` : '';
  }

  function clearTmwActiveQr() {
    tmwActiveIdPay = '';
    tmwRemainSec = 0;
    if (tmwTimerHandle) { clearInterval(tmwTimerHandle); tmwTimerHandle = null; }
    const img = $('#tmw-qr-img');
    const ph = $('#tmw-qr-placeholder');
    if (img) { img.hidden = true; img.removeAttribute('src'); }
    if (ph) ph.hidden = false;
    if ($('#tmw-exact-amt')) $('#tmw-exact-amt').hidden = true;
    if ($('#tmw-exact-warn')) $('#tmw-exact-warn').hidden = true;
    if ($('#tmw-timer')) $('#tmw-timer').hidden = true;
    if ($('#btn-tmw-confirm')) $('#btn-tmw-confirm').disabled = true;
    if ($('#btn-tmw-cancel')) $('#btn-tmw-cancel').hidden = true;
  }

  function startTmwTimer(seconds) {
    if (tmwTimerHandle) clearInterval(tmwTimerHandle);
    tmwRemainSec = Math.max(0, Math.floor(Number(seconds || 600)));
    const timerEl = $('#tmw-timer');
    const confirmBtn = $('#btn-tmw-confirm');
    const renderTick = () => {
      if (!timerEl) return;
      timerEl.hidden = false;
      if (tmwRemainSec <= 0) {
        clearInterval(tmwTimerHandle);
        tmwTimerHandle = null;
        timerEl.textContent = 'หมดเวลาโอนเงิน กรุณากด "ยกเลิก / สร้าง QR ใหม่"';
        if (confirmBtn) confirmBtn.disabled = true;
        return;
      }
      const mm = String(Math.floor(tmwRemainSec / 60)).padStart(2, '0');
      const ss = String(tmwRemainSec % 60).padStart(2, '0');
      timerEl.textContent = `เหลือเวลาโอน: ${mm} : ${ss}`;
    };
    renderTick();
    tmwTimerHandle = setInterval(() => {
      tmwRemainSec -= 1;
      renderTick();
    }, 1000);
  }

  $$('#tmw-amount-presets button').forEach((btn) => {
    btn.addEventListener('click', () => {
      $$('#tmw-amount-presets button').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
      const inp = $('#tmw-amount-input');
      if (inp) inp.value = btn.dataset.amt;
      updateTmwPreview();
    });
  });

  $('#tmw-amount-input')?.addEventListener('input', () => {
    const val = String($('#tmw-amount-input').value || '');
    $$('#tmw-amount-presets button').forEach((b) => b.classList.toggle('active', b.dataset.amt === val));
    updateTmwPreview();
  });

  $('#btn-tmw-create')?.addEventListener('click', async () => {
    const btn = $('#btn-tmw-create');
    const amt = Math.floor(Number($('#tmw-amount-input')?.value || 0));
    const minB = dash ? Number(dash.settings.MinTopupBaht || 50) : 50;
    if (!Number.isFinite(amt) || amt < minB) {
      toast(`กรุณาระบุยอดเติมเงินอย่างน้อย ${fmt(minB)} บาท (จำนวนเต็ม)`, true);
      return;
    }
    btn.disabled = true;
    try {
      await ensureCsrf();
      const res = await api('/api/member/tmw/create', { method: 'POST', json: { amountBaht: amt } });
      tmwActiveIdPay = res.idPay;
      const img = $('#tmw-qr-img');
      img.src = `data:image/png;base64,${res.qrBase64}`;
      img.hidden = false;
      $('#tmw-qr-placeholder').hidden = true;
      $('#tmw-acc-name').textContent = `ชื่อบัญชี: ${res.promptPayName || '-'} (${res.promptPayNo || '-'})`;
      $('#tmw-exact-amt').textContent = `โอนตรงยอด: ${res.amountExact} บาท`;
      $('#tmw-exact-amt').hidden = false;
      $('#tmw-exact-warn').hidden = false;
      $('#btn-tmw-confirm').disabled = false;
      $('#btn-tmw-cancel').hidden = false;
      startTmwTimer(res.timeOutSec || 600);
      toast(res.message || 'สร้าง QR Code สำเร็จ');
    } catch (err) {
      toast(err.message, true);
    } finally {
      btn.disabled = false;
    }
  });

  $('#btn-tmw-confirm')?.addEventListener('click', async () => {
    if (!tmwActiveIdPay) return;
    const btn = $('#btn-tmw-confirm');
    btn.disabled = true;
    try {
      await ensureCsrf();
      const res = await api('/api/member/tmw/confirm', { method: 'POST', json: { idPay: tmwActiveIdPay } });
      clearTmwActiveQr();
      toast(res.message || 'เติมเงินสำเร็จแล้ว!');
      await loadDashboard();
    } catch (err) {
      toast(err.message, true);
      if (tmwActiveIdPay && tmwRemainSec > 0) btn.disabled = false;
    }
  });

  $('#btn-tmw-cancel')?.addEventListener('click', async () => {
    const oldId = tmwActiveIdPay;
    clearTmwActiveQr();
    if (oldId) {
      try {
        await ensureCsrf();
        await api('/api/member/tmw/cancel', { method: 'POST', json: { idPay: oldId } });
      } catch {}
    }
    toast('ยกเลิกรายการ QR แล้ว สามารถสร้างรายการใหม่ได้ทันที');
  });

  $('#btn-copy-pp').addEventListener('click', async () => {
    const num = $('#pp-number').textContent;
    try { await navigator.clipboard.writeText(num); toast(`คัดลอก ${num} แล้ว`); } catch { toast(num); }
  });

  $('#slip-input').addEventListener('change', (e) => {
    const f = e.target.files[0];
    const img = $('#slip-preview');
    if (!f) { img.hidden = true; return; }
    const reader = new FileReader();
    reader.onload = () => { img.src = reader.result; img.hidden = false; };
    reader.readAsDataURL(f);
  });

  $('#topup-form').addEventListener('submit', async (e) => {
    e.preventDefault();
    const form = e.target;
    const btn = form.querySelector('button[type="submit"]');
    btn.disabled = true;
    try {
      await ensureCsrf();
      const fd = new FormData(form);
      const res = await api('/api/member/topup', { method: 'POST', body: fd });
      toast(res.message || 'ส่งสลิปเรียบร้อยแล้ว');
      form.reset();
      $('#slip-preview').hidden = true;
      $('#topup-preview-pts').textContent = '';
      await loadDashboard();
    } catch (err) {
      toast(err.message, true);
    } finally {
      btn.disabled = false;
    }
  });

  (async () => {
    await ensureCsrf();
    try {
      await loadDashboard();
    } catch {
      $('#login-view').hidden = false;
    }
  })();
})();
