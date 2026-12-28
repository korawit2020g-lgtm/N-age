'use strict';
let navSeq=0,csrf,me,status,currentTab='dashboard',selectedChar=null,gms=[],users=[],maps=[];
const $=s=>document.querySelector(s),content=$('#content');
function el(tag,text,cls){const n=document.createElement(tag);if(text!==undefined&&text!==null)n.textContent=String(text);if(cls)n.className=cls;return n;}
function button(text,fn,cls='ghost'){const b=el('button',text,cls);b.type='button';b.addEventListener('click',()=>run(fn));return b;}
function message(text,good=false){const m=$('#global-message');m.textContent=text;m.className='message show'+(good?' good':'');}
async function run(fn){try{await fn();}catch(e){message(e.message);}}
async function api(url,method='GET',body){const r=await fetch(url,{method,credentials:'same-origin',headers:method==='GET'?{}:{'Content-Type':'application/json','X-CSRF-TOKEN':csrf},body:body===undefined?undefined:JSON.stringify(body)});if(r.status===401){location.assign('/admin/login');throw Error('หมดเวลาการเข้าสู่ระบบ');}let data;try{data=await r.json();}catch{data={};}if(!r.ok)throw Error(data.error||(r.status===403?'สิทธิ์ของคุณไม่อนุญาตให้ทำรายการนี้':r.status===429?'ทำรายการถี่เกินไป กรุณารอสักครู่':'เชื่อมข้อมูลไม่สำเร็จ'));return data;}
function panel(title,sub){const p=el('div',null,'panel');if(title)p.append(el('h2',title));if(sub)p.append(el('p',sub,'subtle'));return p;}
function table(headers,rows){const wrap=el('div',null,'table-wrap'),t=el('table'),head=el('tr');headers.forEach(x=>head.append(el('th',x)));const thead=el('thead');thead.append(head);t.append(thead);const body=el('tbody');if(!rows.length){const tr=el('tr'),td=el('td','ไม่พบข้อมูล','empty');td.colSpan=headers.length;tr.append(td);body.append(tr);}for(const row of rows){const tr=el('tr');for(const cell of row){const td=el('td');if(cell instanceof Node)td.append(cell);else td.textContent=cell??'—';tr.append(td);}body.append(tr);}t.append(body);wrap.append(t);return wrap;}
function date(v){return v?new Date(v).toLocaleString('th-TH',{dateStyle:'short',timeStyle:'short'}):'—';}
function label(text,name,value='',type='text',options={}){const l=el('label',text),i=el('input');i.name=name;i.type=type;i.value=value??'';Object.assign(i,options);l.append(i);return l;}
function reasonLabel(){return label('เหตุผลในการเปลี่ยน (บันทึกในประวัติ)','reason','','text',{required:true,minLength:5,maxLength:250,placeholder:'เช่น แก้ค่าสถานะตามคำร้องผู้เล่น'});}
function formBusy(f,busy){f.querySelectorAll('button').forEach(b=>b.disabled=busy);}
function review(title,rows,reason){return new Promise(resolve=>{const d=$('#confirm-dialog');$('#confirm-title').textContent=title;const b=$('#confirm-body');b.replaceChildren(table(['ช่อง','ก่อน','หลัง'],rows),el('p','เหตุผล: '+reason,'confirm-reason'));d.returnValue='cancel';d.addEventListener('close',()=>resolve(d.returnValue==='save'),{once:true});d.showModal();});}
function reviewWithReason(title,rows,defaultReason='ลบไอเท็มในตัวละครตามคำสั่งแอดมิน'){return new Promise(resolve=>{const d=$('#confirm-dialog');$('#confirm-title').textContent=title;const b=$('#confirm-body');const lbl=el('label','เหตุผลในการลบ (บันทึกในประวัติ 5–250 ตัวอักษร)','confirm-reason-label');const inp=document.createElement('input');inp.type='text';inp.className='confirm-reason-input';inp.value=defaultReason;inp.required=false;inp.maxLength=250;lbl.append(inp);const err=el('div','','message');b.replaceChildren(table(['ตำแหน่ง','ไอเท็ม','รายละเอียด'],rows),lbl,err);d.returnValue='cancel';const onClose=()=>{d.removeEventListener('cancel',onCancel);const ok=d.returnValue==='save';const reason=inp.value.trim();if(!ok){resolve(null);return;}if(reason.length<5||reason.length>250){err.textContent='กรุณาระบุเหตุผล 5–250 ตัวอักษร';err.className='message show';d.showModal();return;}resolve(reason);};const onCancel=()=>{d.returnValue='cancel';};const form=d.querySelector('form');const onSubmit=e=>{if(e.submitter&&e.submitter.value==='save'){const r=inp.value.trim();if(r.length<5||r.length>250){e.preventDefault();err.textContent='กรุณาระบุเหตุผล 5–250 ตัวอักษร';err.className='message show';inp.focus();return;}}};form.addEventListener('submit',onSubmit);d.addEventListener('cancel',onCancel);d.addEventListener('close',()=>{form.removeEventListener('submit',onSubmit);onClose();},{once:true});d.showModal();setTimeout(()=>inp.focus(),30);});}
function number(v){return Number(v??0).toLocaleString('th-TH');}
const tabs={dashboard:['ภาพรวมเซิร์ฟเวอร์','ข้อมูลจาก SQL และสถานะโปรแกรมเกม'],accounts:['บัญชีผู้เล่น','ค้นหาไอดีและตรวจสถานะ โดยไม่แสดงรหัสผ่าน'],characters:['จัดการตัวละคร','แก้ค่ารายตัว พร้อมตรวจสถานะ offline และเก็บประวัติ'],gms:['บัญชี GM ในเกม','จัดการ NAGE.manage แยกจากบัญชีผู้ดูแลเว็บ'],users:['ผู้ดูแลเว็บไซต์','Owner จัดการทั้งหมด · Editor แก้ตัวละคร · Viewer อ่านข้อมูล'],audit:['ประวัติการเปลี่ยน','ทุกการแก้ไขบันทึกผู้ทำ เหตุผล และค่าก่อน–หลัง']};
async function refreshStatus(){status=await api('/api/admin/status');const state=$('#game-state');state.textContent=status.gameRunning?'เกมกำลังทำงาน':'ไม่พบโปรแกรมเกมที่รันอยู่';state.className='state-pill'+(status.gameRunning?' live':'');}
async function go(tab){const seq=++navSeq;if(!tabs[tab]||(['gms','users','audit'].includes(tab)&&me.role!=='owner'))tab='dashboard';currentTab=tab;selectedChar=null;$('#global-message').className='message';$('#page-name').textContent=tabs[tab][0];$('#page-title').textContent=tabs[tab][0];$('#page-description').textContent=tabs[tab][1];document.querySelectorAll('#navigation button').forEach(b=>b.classList.toggle('selected',b.dataset.tab===tab));content.replaceChildren(el('div','กำลังโหลดข้อมูล…','loading'));await refreshStatus();if(seq!==navSeq)return;if(tab==='dashboard')dashboard();else if(tab==='accounts')await accounts();else if(tab==='characters')await characters();else if(tab==='gms')await gmPage();else if(tab==='users')await userPage();else await audit();}
function dashboard(){content.replaceChildren();const stats=el('div',null,'stat-grid');for(const [key,title,sub]of [['accounts','บัญชีผู้เล่น','บัญชีใน NageMember'],['characters','ตัวละครใช้งาน','used = 1'],['gms','บัญชี GM','ข้อมูลใน Manage'],['audits','ประวัติการจัดการ','รวมการเปลี่ยนผ่านเว็บ']]){const p=el('div',null,'stat-card');p.append(el('div',title,'label'),el('strong',number(status.counts[key])),el('small',sub));stats.append(p);}content.append(stats);const grid=el('div',null,'section-grid'),guide=panel('เลือกงานที่ต้องการ'),quick=panel('การแก้ไขที่ตรวจสอบย้อนหลังได้');const list=el('ul',null,'guide-list');['ให้ผู้เล่นสมัครผ่านหน้าสมัคร โดยไม่ต้องเข้าแผงแอดมิน','ค้นหาบัญชีผู้เล่น แล้วกด "＋ แอดพอยต์" เพื่อเติมพอยต์เข้าระบบ Member ไว้ทดสอบซื้อไอเท็ม','ค้นหาตัวละคร แล้วเลือกแก้ค่าสถานะหรือเงิน และดูตำแหน่งปัจจุบัน','การแก้บัญชี GM ต้องหยุดเกมก่อน แล้วเปิดเกมใหม่'].forEach(t=>list.append(el('li',t)));guide.append(list);const quickActs=el('div',null,'inline-actions');quickActs.append(button('ไปจัดการตัวละคร →',()=>go('characters'),'primary'),button('แอดพอยต์สมาชิก →',()=>go('accounts')));if(me.role==='owner'){const shopLink=el('a','★ จัดการเติมเงิน / เว็บมอลล์ ↗','ghost');shopLink.href='/admin/shop#wallets';shopLink.style.padding='8px 12px';shopLink.style.borderRadius='8px';shopLink.style.border='1px solid rgba(255,255,255,.18)';shopLink.style.textDecoration='none';quickActs.append(shopLink);}quick.append(el('p','ทุกการเปลี่ยนข้อมูลและการแอดพอยต์ต้องมีเหตุผล และเก็บประวัติย้อนหลังในฐานข้อมูลระบบเว็บ'),quickActs);grid.append(guide,quick);content.append(grid,el('div',status.warning,'info-box warning'));}
function searchBar(placeholder,fn){const f=el('form',null,'toolbar'),i=el('input'),b=el('button','ค้นหา','primary');i.placeholder=placeholder;i.maxLength=64;b.type='submit';f.append(i,b);f.addEventListener('submit',e=>{e.preventDefault();run(()=>fn(i.value));});return f;}
async function accounts(){const p=panel('ค้นหาบัญชีผู้เล่น & แอดพอยต์เข้าระบบ Member');const results=el('div');const topBar=el('div',null,'inline-actions');topBar.style.marginBottom='12px';if(me.role==='owner')topBar.append(button('＋ แอดพอยต์ให้บัญชีที่ระบุ',()=>addPointsForm(''),'primary'));p.append(topBar,searchBar('ชื่อบัญชีผู้เล่น',q=>load(q)),results);content.replaceChildren(p);async function load(q=''){const rows=await api('/api/admin/accounts?q='+encodeURIComponent(q));results.replaceChildren(table(['รหัสบัญชี','ชื่อบัญชี','sta_num','วันหมดอายุ','ประเภท','id_lev','ระบบ Member'],rows.map(r=>[r.propid,r.id_loginid,r.sta_num,date(r.id_eday),r.type_num,r.id_lev,me.role==='owner'?button('＋ แอดพอยต์',()=>addPointsForm(r.id_loginid),'primary'):'—'])));}await load();p.append(el('p','sta_num และ id_lev เป็นค่าระบบเดิม ไม่ใช่ระดับ GM; ปุ่ม "＋ แอดพอยต์" จะเติมพอยต์เข้ากระเป๋าเว็บสมาชิก (/member) ทันทีโดยไม่ต้องหยุดเกม','role-note'));}
function addPointsForm(loginId){if(me.role!=='owner')throw Error('เฉพาะสิทธิ์ Owner เท่านั้นที่แอดพอยต์สมาชิกได้');const p=panel('แอดพอยต์เข้าระบบ Member'+(loginId?' · '+loginId:'')),f=el('form');const grid=el('div',null,'form-grid two');const idField=label('ชื่อบัญชีผู้เล่น (Login ID)','loginId',loginId||'','text',{required:true,minLength:3,maxLength:15,placeholder:'เช่น nage111'});const ptField=label('จำนวนพอยต์ที่ต้องการเพิ่ม/ลด (+/-)','deltaPoints','10000','number',{required:true,step:'1'});const bahtField=label('บวกยอดเติมสะสม (บาท · 0 = ไม่เพิ่ม, ใช้ทดสอบโปรสะสม)','addTopupBaht','0','number',{required:true,min:'0',step:'1'});const reasonField=label('เหตุผล (บันทึกในประวัติ 5–250 ตัวอักษร)','reason','แอดพอยต์ทดสอบซื้อไอเท็มเว็บมอลล์','text',{required:true,minLength:5,maxLength:250});grid.append(idField,ptField,bahtField,reasonField);const ptPresets=el('div',null,'inline-actions');ptPresets.style.margin='10px 0';ptPresets.append(el('span','เลือกพอยต์ด่วน: ','subtle'));for(const amt of [500,1000,5000,10000,50000,100000]){ptPresets.append(button('+'+number(amt),()=>{ptField.querySelector('input').value=String(amt);}));}const bahtPresets=el('div',null,'inline-actions');bahtPresets.style.margin='6px 0 14px';bahtPresets.append(el('span','เลือกยอดสะสมด่วน: ','subtle'));for(const b of [0,100,500,1000,3000,5000]){bahtPresets.append(button(b===0?'0 บาท':'+'+number(b)+' บาท',()=>{bahtField.querySelector('input').value=String(b);}));}f.append(grid,ptPresets,bahtPresets);const actions=el('div',null,'actions'),save=el('button','ยืนยันแอดพอยต์เข้า Member','primary');save.type='submit';actions.append(button('← กลับรายการบัญชี',accounts,'secondary'),save);f.append(actions);f.addEventListener('submit',async e=>{e.preventDefault();formBusy(f,true);try{const data=Object.fromEntries(new FormData(f));const delta=Number(data.deltaPoints),baht=Number(data.addTopupBaht);if(!Number.isFinite(delta)||delta===0&&baht===0)throw Error('กรุณาระบุพอยต์หรือยอดสะสมที่ต้องการปรับ');const res=await api('/api/admin/shop/wallets/adjust','POST',{loginId:String(data.loginId||'').trim(),deltaPoints:delta,addTopupBaht:baht,reason:String(data.reason||'').trim()});message('แอดพอยต์ให้ '+res.loginId+' สำเร็จ! พอยต์คงเหลือในระบบ Member: '+number(res.balance)+' พอยต์ (ไปซื้อไอเท็มได้ที่ /member)',true);await accounts();}catch(err){message(err.message);}finally{formBusy(f,false);}});p.append(f);content.replaceChildren(p);}
async function characters(){const p=panel('ค้นหาตัวละคร'),results=el('div');p.append(searchBar('ชื่อตัวละคร หรือ charPropID',q=>load(q)),results);content.replaceChildren(p);async function load(q=''){const rows=await api('/api/admin/characters?q='+encodeURIComponent(q));results.replaceChildren(table(['ID','ตัวละคร','เลเวล','เงินตัว','เงินธนาคาร','แผนที่',''],rows.map(r=>[r.charPropID,r.charName,r.Lv,number(r.money),number(r.bankmoney),r.cmap,button('เปิดข้อมูล →',()=>editCharacter(r.charPropID))])));}await load();}
const fields={Lv:['เลเวลต่อสู้',1,350],hero:['ระดับ Hero (0=ปกติ, 1=Hero, 2=S-Hero)',0,2],Exp:['EXP ต่อสู้',0,'9223372036854775807'],ecLv:['เลเวล ecLv',0,255],ecExp:['EXP ecExp',0,2147483647],HP:['HP',0,65535],SP:['SP',0,65535],STM:['Stamina',0,65535],Str:['STR',0,10000],Dex:['DEX',0,10000],Esp:['ESP',0,10000],Spt:['SPT',0,10000],Int:['INT',0,10000],lvpoint:['แต้มความสามารถ',0,100000],skpoint:['แต้มทักษะ',0,255],money:['เงินตัวละคร',0,2147483647],bankmoney:['เงินธนาคาร',0,2147483647],ccity:['เมือง ccity',0,255],cmap:['แผนที่ cmap',1,31],x:['พิกัด X',-32768,32767],z:['พิกัด Z',-32768,32767],struct:['โครงสร้าง struct',-32768,32767],layer:['ชั้น layer',0,255]};
const groups={stats:['Lv','hero','Exp','ecLv','ecExp','HP','SP','STM','Str','Dex','Esp','Spt','Int','lvpoint','skpoint'],money:['money','bankmoney']};
const classNames={0:'หมัด (Fighter)',2:'อาวุธ (Martial)',6:'พลังจิตโจมตี (ESP)',7:'ปืน / สนับสนุน (Gunner)'};
function itemIconImg(itemId){const img=document.createElement('img');img.className='item-icon';img.src='/api/item-icon/'+itemId;img.alt='';img.loading='lazy';return img;}
async function editCharacter(id,subTab='overview'){
  const seq=++navSeq;
  const [row,mapList]=await Promise.all([api('/api/admin/characters/'+id),maps.length?Promise.resolve(maps):api('/api/admin/maps').catch(()=>[])]);
  if(seq!==navSeq)return;
  if(!maps.length&&Array.isArray(mapList))maps=mapList;
  selectedChar=row;
  content.replaceChildren();
  const head=el('div',null,'editor-head');
  const name=el('div');
  name.append(el('h2',selectedChar.charName+' (Lv.'+selectedChar.Lv+')'),el('p','charPropID '+id+' · เข้าล่าสุด '+date(selectedChar.glogin)+' · ออกล่าสุด '+date(selectedChar.glogout),'subtle'));
  head.append(name,button('← กลับรายการตัวละคร',characters));
  content.append(head);

  if(selectedChar.owner&&selectedChar.owner.loginId){
    const ob=el('div',null,'owner-banner');
    ob.append(el('div','บัญชีเจ้าของ: '+selectedChar.owner.loginId+' (propid '+selectedChar.owner.memberPropId+') · พอยต์ระบบ Member: '+number(selectedChar.owner.pointsBalance)+' Pt'));
    if(me.role==='owner')ob.append(button('＋ แอดพอยต์ให้ไอดี '+selectedChar.owner.loginId,()=>addPointsForm(selectedChar.owner.loginId),'primary'));
    content.append(ob);
  }

  const subBar=el('div',null,'subtabs');
  for(const [k,t]of [['overview','ข้อมูล / สเตตัส / วาร์ป / เปลี่ยนชื่อ'],['skills','จัดการสกิลตัวละคร'],['inventory','จัดการไอเท็ม & เสกของ (พร้อมไอคอน)']]){
    const b=el('button',t,subTab===k?'active':'');
    b.type='button';
    b.addEventListener('click',()=>run(()=>editCharacter(id,k)));
    subBar.append(b);
  }
  content.append(subBar);

  if(subTab==='overview'){
    content.append(el('div','ให้ออกจากเกมก่อนและรอ 30 วินาที หากยังไม่มี mapping บัญชี ต้องหยุดเซิร์ฟเวอร์ก่อนแก้ตัวละครนี้','info-box'));
    if(me.role==='viewer')content.append(el('div','สิทธิ์ Viewer: อ่านข้อมูลได้ แต่บันทึกการเปลี่ยนไม่ได้','info-box warning'));
    for(const [group,keys]of Object.entries(groups)){
      const title={stats:'ค่าสถานะและเลเวล',money:'เงินตัวละครและธนาคาร'}[group],p=panel(title),f=el('form'),grid=el('div',null,'form-grid');
      if(group==='stats')p.append(el('div','กฎเดิม SetChrValue อาจล้าง EXP เมื่อเลเวลมากกว่า 300 แม้เว็บจะไม่เรียก SP นี้ การบันทึกจากเกมเดิมยังมีผลได้','info-box warning'));
      for(const key of keys){
        const [fname,min,max]=fields[key];
        grid.append(label(fname+' · '+key,key,selectedChar[key],key==='Exp'?'text':'number',key==='Exp'?{inputMode:'numeric',pattern:'[0-9]+',maxLength:19,required:true,readOnly:me.role==='viewer'}:{min:String(min),max:String(max),step:'1',required:true,readOnly:me.role==='viewer'}));
      }
      f.append(grid);
      const foot=el('div',null,'form-footer'),why=reasonLabel(),save=el('button','ตรวจสอบและบันทึก','primary');
      save.type='submit';save.disabled=me.role==='viewer';foot.append(why,save);f.append(foot);
      f.addEventListener('submit',async e=>{
        e.preventDefault();formBusy(f,true);
        try{
          const data=Object.fromEntries(new FormData(f)),reason=data.reason,values={};
          for(const key of keys)if(String(data[key])!==String(selectedChar[key]??''))values[key]=String(data[key]);
          if(!Object.keys(values).length)throw Error('ยังไม่มีค่าที่เปลี่ยน');
          const rows=Object.keys(values).map(k=>[k,selectedChar[k],values[k]]);
          if(!await review('แก้ '+selectedChar.charName+' · '+title,rows,reason))return;
          await api('/api/admin/characters/'+id,'PATCH',{group,editToken:selectedChar.editToken,values,reason});
          await editCharacter(id,'overview');message('บันทึก '+title+' พร้อมประวัติแล้ว',true);
        }catch(e){message(e.message);}finally{formBusy(f,false);if(me.role==='viewer')save.disabled=true;}
      });
      p.append(f);content.append(p);
    }

    // Warp / Location editor using mapprop
    const wp=panel('วาร์ปย้ายแผนที่ / แก้ตำแหน่งตัวละคร','เลือกแผนที่จาก mapprop เพื่อกรอกพิกัดอัตโนมัติ (แก้ตัวละครติดแมพหรือย้ายเมือง)');
    const wf=el('form');
    if(maps.length){
      const mapRow=el('div',null,'inline-actions');mapRow.style.flexWrap='wrap';mapRow.style.marginBottom='10px';
      const msel=el('select');msel.style.maxWidth='360px';msel.style.marginTop='0';
      const ph=el('option','— เลือกแผนที่ปลายทางจาก mapprop —');ph.value='';msel.append(ph);
      for(const m of maps){const o=el('option',`Map ${m.mid} · ${m.mapname||''} (city=${m.city}, ${m.px},${m.pz})`);o.value=String(m.mid);msel.append(o);}
      const applyMap=()=>{const m=maps.find(x=>String(x.mid)===msel.value);if(!m)return;wf.elements.ccity.value=String(m.city);wf.elements.cmap.value=String(m.mid);wf.elements.x.value=String(m.logx??m.px??0);wf.elements.z.value=String(m.logz??m.pz??0);wf.elements.struct.value='0';wf.elements.layer.value='0';};
      msel.addEventListener('change',applyMap);
      const borbonBtn=button('รีเซ็ตพิกัดกลับเมืองบอร์บอน',()=>{const b=maps.find(x=>Number(x.mid)===1);if(b){msel.value='1';applyMap();}else{wf.elements.ccity.value='1';wf.elements.cmap.value='1';wf.elements.x.value='480';wf.elements.z.value='480';wf.elements.struct.value='0';wf.elements.layer.value='0';}});
      mapRow.append(msel,borbonBtn);wf.append(mapRow);
    }
    const wgrid=el('div',null,'form-grid');
    for(const key of ['ccity','cmap','x','z','struct','layer']){
      const [fname,min,max]=fields[key];
      wgrid.append(label(fname+' · '+key,key,selectedChar[key],'number',{min:String(min),max:String(max),step:'1',required:true,readOnly:me.role==='viewer'}));
    }
    wf.append(wgrid);
    const wfoot=el('div',null,'form-footer'),wsave=el('button','ยืนยันวาร์ปตำแหน่ง','primary');wsave.type='submit';wsave.disabled=me.role==='viewer';
    wfoot.append(reasonLabel(),wsave);wf.append(wfoot);
    wf.addEventListener('submit',async e=>{
      e.preventDefault();formBusy(wf,true);
      try{
        const data=Object.fromEntries(new FormData(wf)),reason=data.reason,values={};
        for(const key of ['ccity','cmap','x','z','struct','layer'])values[key]=String(data[key]);
        const rows=Object.keys(values).map(k=>[k,selectedChar[k],values[k]]);
        if(!await review('วาร์ปตำแหน่ง '+selectedChar.charName,rows,reason))return;
        await api('/api/admin/characters/'+id,'PATCH',{group:'location',editToken:selectedChar.editToken,values,reason});
        await editCharacter(id,'overview');message('บันทึกตำแหน่งใหม่พร้อมประวัติแล้ว',true);
      }catch(e){message(e.message);}finally{formBusy(wf,false);if(me.role==='viewer')wsave.disabled=true;}
    });
    wp.append(wf);content.append(wp);

    // Rename character
    const rp=panel('เปลี่ยนชื่อตัวละคร','รองรับภาษาไทยและอังกฤษ ความยาว 2–15 ตัวอักษร (อัปเดตทั้ง CharInfo และ charname_1)');
    const rf=el('form'),rgrid=el('div',null,'form-grid two');
    rgrid.append(label('ชื่อตัวละครใหม่','newName',selectedChar.charName,'text',{required:true,minLength:2,maxLength:15,readOnly:me.role==='viewer'}),reasonLabel());
    rf.append(rgrid);
    const racts=el('div',null,'actions'),rsave=el('button','เปลี่ยนชื่อตัวละคร','primary');rsave.type='submit';rsave.disabled=me.role==='viewer';
    racts.append(rsave);rf.append(racts);
    rf.addEventListener('submit',async e=>{
      e.preventDefault();formBusy(rf,true);
      try{
        const data=Object.fromEntries(new FormData(rf)),newName=String(data.newName||'').trim();
        if(newName===selectedChar.charName)throw Error('ชื่อใหม่ต้องต่างจากชื่อเดิม');
        if(!await review('เปลี่ยนชื่อตัวละคร',[['charName',selectedChar.charName,newName]],data.reason))return;
        await api('/api/admin/characters/'+id+'/rename','POST',{newName,editToken:selectedChar.editToken,reason:data.reason});
        await editCharacter(id,'overview');message('เปลี่ยนชื่อตัวละครเป็น "'+newName+'" แล้ว',true);
      }catch(e){message(e.message);}finally{formBusy(rf,false);if(me.role==='viewer')rsave.disabled=true;}
    });
    rp.append(rf);content.append(rp);
  }
  else if(subTab==='skills'){
    await renderCharacterSkillsTab(id,seq);
  }
  else if(subTab==='inventory'){
    await renderCharacterInventoryTab(id,seq);
  }
}

async function renderCharacterSkillsTab(id,seq){
  const [sk,baks]=await Promise.all([api('/api/admin/characters/'+id+'/skills'),me.role==='owner'?api('/api/admin/characters/'+id+'/packed-backups?scope=skills').catch(()=>[]):Promise.resolve([])]);
  if(seq!==navSeq)return;
  const ro=me.role!=='owner'||sk.gameRunning;
  if(sk.gameRunning)content.append(el('div','เซิร์ฟเวอร์เกมกำลังทำงาน: ดูสกิลได้ แต่ต้องหยุดเกมก่อนบันทึกสกิล (เพื่อป้องกันเซิร์ฟเวอร์เซฟทับข้อมูล binary)','info-box warning'));
  else if(me.role!=='owner')content.append(el('div','เฉพาะสิทธิ์ Owner เท่านั้นที่บันทึกการแก้ไขสกิลได้','info-box warning'));

  const p=panel('จัดการสกิลตัวละคร · สายอาชีพ: '+(classNames[sk.baseSkill]||'รหัส '+sk.baseSkill),'ปรับเลเวลสกิลพื้นฐาน 8 สาย, เพิ่ม/ลดแต้มสกิลพิเศษทั้งหมด และแต้มสกิลคงเหลือ (สำรองอัตโนมัติก่อนบันทึก)');
  const f=el('form');

  const topTools=el('div',null,'inline-actions');topTools.style.flexWrap='wrap';topTools.style.marginBottom='12px';
  const availLbl=label('แต้มสกิลคงเหลือ (skpoint)','availablePoints',sk.availablePoints,'number',{min:'0',max:'255',step:'1',readOnly:ro});
  availLbl.style.marginTop='0';availLbl.style.maxWidth='220px';
  const bMaxSp=button('ตั้งสกิลพิเศษทุกสกิล = เต็ม (Max)',()=>{f.querySelectorAll('[data-sp-input]').forEach(inp=>{inp.value=inp.max;});});
  const bZeroSp=button('รีเซ็ตสกิลพิเศษทั้งหมด = 0',()=>{f.querySelectorAll('[data-sp-input]').forEach(inp=>{inp.value='0';});});
  bMaxSp.disabled=bZeroSp.disabled=ro;
  topTools.append(availLbl,bMaxSp,bZeroSp);
  f.append(topTools);

  f.append(el('h3','1) สกิลพื้นฐาน (Basic Skills 8 สาย)'));
  const bgrid=el('div',null,'skill-grid');
  for(const b of sk.basic){
    const card=el('div',null,'skill-card');
    const info=el('div');info.append(el('strong',b.name),el('div','Lv ปัจจุบัน: '+b.level+' · EXP: '+number(b.exp),'subtle'));
    const sel=el('select');sel.dataset.basicIndex=String(b.index);sel.dataset.basicName=b.name;sel.dataset.origExp=String(b.exp);sel.disabled=ro;
    let matched=false;
    for(const lvRow of (b.levels||[])){
      const o=el('option','Lv '+lvRow.level+' (EXP '+number(lvRow.exp)+')');
      o.value=String(lvRow.exp);
      if(Number(lvRow.level)===Number(b.level)){o.selected=true;matched=true;}
      sel.append(o);
    }
    if(!matched){const o=el('option','ค่าเดิม (EXP '+b.exp+')');o.value=String(b.exp);o.selected=true;sel.prepend(o);}
    card.append(info,sel);bgrid.append(card);
  }
  f.append(bgrid);

  const hSp=el('h3','2) สกิลพิเศษประจำสายอาชีพ ('+(sk.special?.length||0)+' สกิล)');hSp.style.marginTop='20px';
  f.append(hSp);
  if(!sk.special||!sk.special.length){
    f.append(el('div','ไม่พบรายการสกิลพิเศษสำหรับสายอาชีพนี้ในฐานข้อมูล','info-box'));
  }else{
    const sgrid=el('div',null,'skill-grid');
    for(const sp of sk.special){
      const card=el('div',null,'skill-card');
      const info=el('div');
      info.append(el('strong','#'+sp.id+' · '+(sp.name||'Skill '+sp.id)),el('div','สูงสุด '+sp.maxPoints+' แต้ม · ต้องการสกิลพื้นฐาน Lv '+sp.needSkillLevel,'subtle'));
      const inp=el('input');inp.type='number';inp.min='0';inp.max=String(sp.maxPoints);inp.step='1';inp.value=String(sp.points);inp.readOnly=ro;
      inp.dataset.spInput='1';inp.dataset.spId=String(sp.id);inp.dataset.origPt=String(sp.points);
      card.append(info,inp);sgrid.append(card);
    }
    f.append(sgrid);
  }

  const foot=el('div',null,'form-footer'),save=el('button','ตรวจสอบและบันทึกสกิล','primary');save.type='submit';save.disabled=ro;
  foot.append(reasonLabel(),save);f.append(foot);
  f.addEventListener('submit',async e=>{
    e.preventDefault();formBusy(f,true);
    try{
      const reason=String(new FormData(f).get('reason')||'').trim();
      const basicExp={},points={},diff=[];
      f.querySelectorAll('select[data-basic-index]').forEach(sel=>{
        if(sel.value!==sel.dataset.origExp){basicExp[sel.dataset.basicIndex]=sel.value;diff.push(['Basic: '+sel.dataset.basicName,sel.dataset.origExp,sel.value]);}
      });
      f.querySelectorAll('input[data-sp-input]').forEach(inp=>{
        if(inp.value!==inp.dataset.origPt){points[inp.dataset.spId]=Number(inp.value);diff.push(['Special #'+inp.dataset.spId,inp.dataset.origPt,inp.value]);}
      });
      const apVal=Number(f.elements.availablePoints.value);
      const availablePoints=apVal!==Number(sk.availablePoints)?apVal:null;
      if(availablePoints!==null)diff.push(['skpoint',sk.availablePoints,availablePoints]);
      if(!diff.length)throw Error('ยังไม่มีค่าสกิลที่เปลี่ยน');
      if(!await review('บันทึกสกิล '+sk.name,diff,reason))return;
      const res=await api('/api/admin/characters/'+id+'/skills','PATCH',{basicExp,points,availablePoints,editToken:sk.editToken,reason});
      await editCharacter(id,'skills');message(res.message+' (Backup: '+res.backupId+')',true);
    }catch(err){message(err.message);}finally{formBusy(f,false);if(ro)save.disabled=true;}
  });
  p.append(f);content.append(p);

  if(baks.length){
    const bp=panel('ประวัติสำรองสกิล (Packed Backups)');
    bp.append(table(['เวลา','Backup ID','ผู้ทำ','เหตุผล','กู้คืน'],baks.slice(0,15).map(b=>[date(b.CreatedUtc),b.BackupId,b.Actor,b.Reason,button('กู้คืนชุดนี้',async()=>{
      if(sk.gameRunning)throw Error('ต้องหยุดเซิร์ฟเวอร์เกมก่อนกู้คืน');
      const reason=prompt('ระบุเหตุผลการกู้คืนสกิล (5–250 ตัวอักษร):','กู้คืนข้อมูลสกิลก่อนหน้า');if(!reason)return;
      await api('/api/admin/characters/'+id+'/packed-restore','POST',{backupId:b.BackupId,editToken:sk.editToken,reason});
      await editCharacter(id,'skills');message('กู้คืนสกิลเรียบร้อยแล้ว',true);
    })])));
    content.append(bp);
  }
}

async function renderCharacterInventoryTab(id,seq){
  const [inv,baks]=await Promise.all([api('/api/admin/characters/'+id+'/inventory'),me.role==='owner'?api('/api/admin/characters/'+id+'/packed-backups').catch(()=>[]):Promise.resolve([])]);
  if(seq!==navSeq)return;
  const invBaks=(Array.isArray(baks)?baks:[]).filter(b=>b.Scope==='inventory'||b.Scope==='equipment');
  const roGrantEdit=me.role!=='owner'||inv.gameRunning;
  const canDelete=me.role==='owner'&&Boolean(inv.offlineReady);
  const selectedKeys=new Map();

  if(me.role!=='owner'){
    content.append(el('div','เฉพาะสิทธิ์ Owner เท่านั้นที่เสก แก้ หรือลบไอเท็มได้','info-box warning'));
  }else if(inv.gameRunning&&inv.offlineReady){
    const okBox=el('div',null,'info-box ok inv-status-row');
    okBox.append(el('span','ตัวละครออฟไลน์แล้ว (>30 วินาที) สามารถลบไอเท็มในกระเป๋า / คลัง / อุปกรณ์สวมใส่ / มือ ได้ทันทีโดยไม่ต้องปิดเซิร์ฟเวอร์เกม (การเสก/แก้/ย้ายช่องยังต้องปิดเกมหรือส่งผ่านเว็บมอลล์)'),button('รีเฟรชสถานะ',()=>editCharacter(id,'inventory')));
    content.append(okBox);
  }else if(inv.gameRunning&&!inv.offlineReady){
    const warnBox=el('div',null,'info-box warning inv-status-row');
    warnBox.append(el('span','ยังไม่สามารถลบไอเท็มได้: '+(inv.offlineReason||'กรุณาออกจากเกมและรอ 30 วินาที')+' (หรือใช้ระบบเว็บมอลล์เพื่อส่งของขณะเปิดเกม)'),button('รีเฟรชสถานะ',()=>editCharacter(id,'inventory')));
    content.append(warnBox);
  }

  const areaShort={inventory:'กระเป๋า',warehouse:'คลัง',equipment:'อุปกรณ์สวมใส่',hand:'มือ'};
  const areaLabels={
    inventory:'กระเป๋าหลัก (Inventory · 18 ช่อง)',
    warehouse:'คลัง / ช่องวางกล่อง (Warehouse · 12 ช่อง)',
    equipment:'อุปกรณ์สวมใส่ (Equipment · 9 ช่อง · ลบได้เมื่อออฟไลน์)',
    hand:'มือ / ถือชั่วคราว (Hand · 1 ช่อง · ลบได้เมื่อออฟไลน์)'
  };

  async function runDelete(items,title,defaultReason){
    if(!items.length)return;
    const rows=items.map(x=>[
      (areaShort[x.area]||x.area)+' #'+(x.slot+1),
      '#'+x.itemId+' '+(x.name||''),
      'จำนวน '+x.count+(x.serial?' · Serial '+x.serial:'')
    ]);
    const reason=await reviewWithReason(title,rows,defaultReason);
    if(!reason)return;
    const payload=items.map(x=>({area:x.area,slot:x.slot,expectedItemId:x.itemId}));
    const res=await api('/api/admin/characters/'+id+'/inventory/delete','POST',{items:payload,editToken:inv.editToken,reason});
    await editCharacter(id,'inventory');
    message((res.message||'ลบไอเท็มเรียบร้อยแล้ว')+(res.backupId?' (Backup: '+res.backupId+')':''),true);
  }

  // Grant Item panel with real icon catalog search
  const gp=panel('เสก / เพิ่มไอเท็มให้ตัวละคร (พร้อมค้นหาและรูปไอคอนจริง)','ค้นหาจากชื่อหรือ ItemID แล้วคลิกเลือกเพื่อเสกเข้ากระเป๋า (18 ช่อง) หรือคลัง/กล่อง (12 ช่อง)');
  const searchRow=el('div',null,'toolbar');searchRow.style.margin='10px 0';
  const sInp=el('input');sInp.placeholder='พิมพ์ชื่อไอเท็ม หรือเลข ItemID เช่น 12010, 33006';sInp.style.maxWidth='360px';
  const sBtn=el('button','ค้นหาไอเท็ม','secondary');sBtn.type='button';
  searchRow.append(sInp,sBtn);
  const pickList=el('div',null,'item-picker-list');
  gp.append(searchRow,pickList);

  const gf=el('form'),ggrid=el('div',null,'form-grid');
  const fItemId=label('รหัสไอเท็ม (ItemID)','itemId','','number',{min:'1',max:'65535',required:true,readOnly:roGrantEdit});
  const fCount=label('จำนวนชิ้น (แบ่งกองอัตโนมัติตาม maxcount)','count','1','number',{min:'1',max:'500',required:true,readOnly:roGrantEdit});
  const fDur=label('ความทนทาน (เว้นว่าง = ค่าเริ่มต้นของไอเท็ม)','durability','','number',{min:'0',max:'32767',readOnly:roGrantEdit});
  const fAreaLbl=el('label','ปลายทาง');const fArea=el('select');fArea.name='area';fArea.disabled=roGrantEdit;
  for(const [v,t]of [['inventory','กระเป๋าหลัก (18 ช่อง)'],['warehouse','คลัง / ช่องวางกล่อง (12 ช่อง)']]){const o=el('option',t);o.value=v;fArea.append(o);}
  fAreaLbl.append(fArea);
  ggrid.append(fItemId,fCount,fDur,fAreaLbl);
  const gSelected=el('div','ยังไม่ได้เลือกไอเท็มจากรายการค้นหา','role-note');
  gf.append(gSelected,ggrid);
  const gfoot=el('div',null,'form-footer'),gsave=el('button','เสกไอเท็มเข้าตัวละคร','primary');gsave.type='submit';gsave.disabled=roGrantEdit;
  gfoot.append(reasonLabel(),gsave);gf.append(gfoot);
  gp.append(gf);content.append(gp);

  async function doSearch(){
    pickList.replaceChildren(el('div','กำลังค้นหา…','subtle'));
    try{
      const rows=await api('/api/admin/items?q='+encodeURIComponent(sInp.value.trim()));
      pickList.replaceChildren();
      if(!rows.length){pickList.append(el('div','ไม่พบไอเท็มที่ตรงกัน','subtle'));return;}
      for(const r of rows.slice(0,30)){
        const row=el('div',null,'item-pick-row');
        const info=el('div');info.style.flex='1';
        info.append(el('strong','#'+r.ItemID+' · '+(r.ItemName||'')),el('div','maxcount: '+(r.maxcount??1)+' · durability: '+(r.durability??0)+' · catag: '+(r.catag??'-'),'subtle'));
        const pickBtn=button('เลือกเสก',()=>{
          fItemId.querySelector('input').value=String(r.ItemID);
          fDur.querySelector('input').value=String(Math.trunc(Number(r.durability??0)));
          gSelected.replaceChildren(itemIconImg(r.ItemID),el('span',' เลือกแล้ว: #'+r.ItemID+' '+r.ItemName+' (max/กอง = '+(r.maxcount??1)+')'));
          gSelected.style.display='flex';gSelected.style.alignItems='center';gSelected.style.gap='8px';
        },'primary');
        pickBtn.disabled=roGrantEdit;
        row.append(itemIconImg(r.ItemID),info,pickBtn);
        pickList.append(row);
      }
    }catch(err){pickList.replaceChildren(el('div',err.message,'subtle'));}
  }
  sBtn.addEventListener('click',()=>run(doSearch));
  sInp.addEventListener('keydown',e=>{if(e.key==='Enter'){e.preventDefault();run(doSearch);}});

  gf.addEventListener('submit',async e=>{
    e.preventDefault();formBusy(gf,true);
    try{
      const fd=Object.fromEntries(new FormData(gf));
      const itemId=Number(fd.itemId),count=Number(fd.count),dur=fd.durability!==''?Number(fd.durability):null;
      if(!await review('เสกไอเท็มให้ '+inv.name,[['ItemID', '—', itemId],['จำนวน','—',count],['ปลายทาง','—',fd.area]],fd.reason))return;
      const res=await api('/api/admin/characters/'+id+'/inventory','POST',{operation:'grant',area:fd.area,slot:-1,itemId,count,durability:dur,destinationArea:null,destinationSlot:0,editToken:inv.editToken,reason:fd.reason});
      await editCharacter(id,'inventory');message(res.message+' (Backup: '+res.backupId+')',true);
    }catch(err){message(err.message);}finally{formBusy(gf,false);if(roGrantEdit)gsave.disabled=true;}
  });

  // Bulk delete toolbar
  let updateBulkBar=()=>{};
  if(canDelete){
    const bar=el('div',null,'inv-delete-bar');
    const barInfo=el('strong','เลือกไอเท็มสำหรับลบ: 0 ชิ้น');
    const barActs=el('div',null,'inline-actions');
    const bDelSelected=button('ลบไอเท็มที่เลือก',()=>runDelete(Array.from(selectedKeys.values()),'ยืนยันลบไอเท็มที่เลือก ('+selectedKeys.size+' ชิ้น) · '+inv.name,'ลบไอเท็มที่เลือกตามคำสั่งแอดมิน'),'danger-button');
    const bClearSel=button('ล้างการเลือก',()=>{selectedKeys.clear();content.querySelectorAll('.slot-check').forEach(cb=>{cb.checked=false;});content.querySelectorAll('.slot-card.selected').forEach(c=>c.classList.remove('selected'));updateBulkBar();});
    const bRefresh=button('รีเฟรช',()=>editCharacter(id,'inventory'));
    bDelSelected.disabled=true;
    bClearSel.disabled=true;
    updateBulkBar=()=>{
      const n=selectedKeys.size;
      barInfo.textContent='เลือกไอเท็มสำหรับลบ: '+n+' ชิ้น (ทุกการลบจะสำรองข้อมูลใน PackedBackups อัตโนมัติ)';
      bDelSelected.textContent=n>0?'ลบไอเท็มที่เลือก ('+n+' ชิ้น)':'ลบไอเท็มที่เลือก';
      bDelSelected.disabled=n===0;
      bClearSel.disabled=n===0;
    };
    barActs.append(bDelSelected,bClearSel,bRefresh);
    bar.append(barInfo,barActs);
    content.append(bar);
  }

  // Render all 4 areas with real icons
  for(const area of inv.areas){
    const ap=panel();
    const filledSlots=(area.slots||[]).filter(x=>!x.empty);
    const aHead=el('div',null,'area-head');
    aHead.append(el('h2',areaLabels[area.key]||area.key));
    if(canDelete&&filledSlots.length>0){
      const aActs=el('div',null,'area-actions');
      const bSelAll=button('เลือกทั้งหมด ('+filledSlots.length+')',()=>{
        for(const sl of filledSlots){
          const key=area.key+':'+sl.slot;
          selectedKeys.set(key,{area:area.key,slot:sl.slot,itemId:sl.itemId,name:sl.name,count:sl.count,serial:sl.serial});
        }
        ap.querySelectorAll('.slot-check').forEach(cb=>{cb.checked=true;cb.closest('.slot-card')?.classList.add('selected');});
        updateBulkBar();
      });
      const bClearArea=button('ล้างทั้งหมวดนี้ ('+filledSlots.length+' ชิ้น)',()=>{
        const items=filledSlots.map(sl=>({area:area.key,slot:sl.slot,itemId:sl.itemId,name:sl.name,count:sl.count,serial:sl.serial}));
        return runDelete(items,'ยืนยันล้างไอเท็มทั้งหมวด '+(areaShort[area.key]||area.key)+' ('+items.length+' ชิ้น) · '+inv.name,'ล้างไอเท็มใน'+(areaShort[area.key]||area.key)+'ตามคำสั่งแอดมิน');
      },'danger-button');
      aActs.append(bSelAll,bClearArea);
      aHead.append(aActs);
    }
    ap.append(aHead);

    const grid=el('div',null,'slot-grid');
    for(const sl of area.slots){
      const card=el('div',null,'slot-card'+(sl.empty?'':' filled'));
      const sh=el('div',null,'slot-head');
      const shLeft=el('span',null,'slot-head-left');
      if(!sl.empty&&canDelete){
        const cb=document.createElement('input');
        cb.type='checkbox';
        cb.className='slot-check';
        cb.title='เลือกเพื่อลบ';
        cb.addEventListener('change',()=>{
          const key=area.key+':'+sl.slot;
          if(cb.checked){
            selectedKeys.set(key,{area:area.key,slot:sl.slot,itemId:sl.itemId,name:sl.name,count:sl.count,serial:sl.serial});
            card.classList.add('selected');
          }else{
            selectedKeys.delete(key);
            card.classList.remove('selected');
          }
          updateBulkBar();
        });
        shLeft.append(cb);
      }
      shLeft.append(el('span','ช่อง #'+(sl.slot+1)));
      sh.append(shLeft,el('span',sl.empty?'ว่าง':'ID '+sl.itemId));
      card.append(sh);
      if(!sl.empty){
        const si=el('div',null,'slot-item');
        si.append(itemIconImg(sl.itemId),el('div',sl.name||('Item #'+sl.itemId),'slot-name'));
        card.append(si,el('div','จำนวน '+sl.count+'/'+sl.maxCount+' · ทนทาน '+sl.durability,'slot-meta'));
        const acts=el('div',null,'slot-acts');
        if(area.writable&&!roGrantEdit){
          const bEdit=button('แก้',async()=>{
            const newCnt=prompt('จำนวนใหม่ (1–'+sl.maxCount+'):',String(sl.count));if(newCnt===null)return;
            const newDur=prompt('ความทนทานใหม่ (0–32767):',String(sl.durability));if(newDur===null)return;
            const reason=prompt('เหตุผลการแก้ (5–250 ตัวอักษร):','ปรับจำนวน/ความทนทานไอเท็ม');if(!reason)return;
            await api('/api/admin/characters/'+id+'/inventory','POST',{operation:'edit',area:area.key,slot:sl.slot,itemId:sl.itemId,count:Number(newCnt),durability:Number(newDur),destinationArea:null,destinationSlot:0,editToken:inv.editToken,reason});
            await editCharacter(id,'inventory');message('แก้ไขไอเท็มเรียบร้อยแล้ว',true);
          });
          const otherArea=area.key==='inventory'?'warehouse':'inventory';
          const bMove=button(area.key==='inventory'?'→ คลัง':'→ กระเป๋า',async()=>{
            const targetAreaObj=inv.areas.find(a=>a.key===otherArea);
            const free=targetAreaObj?.slots.find(x=>x.empty);
            if(!free)throw Error('ไม่มีช่องว่างใน '+(otherArea==='warehouse'?'คลัง':'กระเป๋า'));
            const reason=prompt('เหตุผลการย้ายช่อง (5–250 ตัวอักษร):','ย้ายไอเท็มระหว่างกระเป๋าและคลัง');if(!reason)return;
            await api('/api/admin/characters/'+id+'/inventory','POST',{operation:'move',area:area.key,slot:sl.slot,itemId:sl.itemId,count:sl.count,durability:sl.durability,destinationArea:otherArea,destinationSlot:free.slot,editToken:inv.editToken,reason});
            await editCharacter(id,'inventory');message('ย้ายไอเท็มแล้ว',true);
          });
          acts.append(bEdit,bMove);
        }
        if(canDelete){
          const bDel=button('ลบ',()=>runDelete(
            [{area:area.key,slot:sl.slot,itemId:sl.itemId,name:sl.name,count:sl.count,serial:sl.serial}],
            'ยืนยันลบไอเท็ม · '+inv.name,
            'ลบไอเท็มออกจาก'+(areaShort[area.key]||area.key)+'ตามคำสั่งแอดมิน'
          ),'danger-button');
          acts.append(bDel);
        }
        if(acts.childNodes.length>0)card.append(acts);
      }else{
        card.append(el('div','— ช่องว่าง —','subtle'));
      }
      grid.append(card);
    }
    ap.append(grid);content.append(ap);
  }

  if(invBaks.length){
    const bp=panel('ประวัติสำรองไอเท็ม (Packed Backups)');
    bp.append(table(['เวลา','หมวด','Backup ID','ผู้ทำ','เหตุผล','กู้คืน'],invBaks.slice(0,20).map(b=>[date(b.CreatedUtc),b.Scope==='equipment'?'สวมใส่/มือ':'กระเป๋า/คลัง',b.BackupId,b.Actor,b.Reason,button('กู้คืนชุดนี้',async()=>{
      if(inv.gameRunning)throw Error('ต้องหยุดเซิร์ฟเวอร์เกมก่อนกู้คืน');
      const reason=prompt('ระบุเหตุผลการกู้คืนไอเท็ม (5–250 ตัวอักษร):','กู้คืนไอเท็มก่อนหน้า');if(!reason)return;
      await api('/api/admin/characters/'+id+'/packed-restore','POST',{backupId:b.BackupId,editToken:inv.editToken,reason});
      await editCharacter(id,'inventory');message('กู้คืนไอเท็มเรียบร้อยแล้ว',true);
    })])));
    content.append(bp);
  }
}
async function gmPage(){const seq=navSeq,rows=await api('/api/admin/gms');if(seq!==navSeq)return;gms=rows;const p=panel('GM ในเกม'),top=el('div',null,'section-title');top.append(el('h3','บัญชีและสิทธิ์ดั้งเดิม'),button('＋ สร้าง GM',()=>gmForm(),'primary'));p.append(top);if(status.gameRunning)p.append(el('div','เกมกำลังทำงาน: ดูข้อมูลได้ แต่ต้องหยุดเกมก่อนสร้าง แก้ หรือลบ GM และเปิดใหม่หลังบันทึก','info-box warning'));p.append(el('p','ค่ารหัส ac_1..ac_5 จะแสดงตามฐานเดิม การสร้างบัญชีใหม่ต้องคัดจาก GM ต้นแบบ จึงไม่เปิดให้เดารหัสสิทธิ์','role-note'));
p.append(table(['รหัส GM','ชื่อบัญชี','IP / พอร์ตเดิม','ac_1..5','จัดการ'],gms.map(g=>{const actions=el('div',null,'inline-actions'),edit=button('แก้ไข',()=>gmForm(g)),del=button('ลบ',async()=>{const reason=prompt('เหตุผลในการลบบัญชี GM (5–250 ตัว)');if(!reason)return;if(!await review('ลบ GM '+g.mlogin_id,[['บัญชี GM',g.mlogin_id,'ลบบัญชี']],reason))return;await api('/api/admin/gms/'+g.mpropid,'DELETE',{login:g.mlogin_id,password:null,templateId:0,editToken:g.editToken,reason});await gmPage();message('ลบ GM และบันทึกประวัติแล้ว',true);},'danger-button');edit.disabled=del.disabled=status.gameRunning;actions.append(edit,del);return[g.mpropid,g.mlogin_id,(g.ip??'')+' / '+(g.port??''),[g.ac_1,g.ac_2,g.ac_3,g.ac_4,g.ac_5].join(' / '),actions];})));content.replaceChildren(p);}
function gmForm(g){if(status.gameRunning)throw Error('หยุดเซิร์ฟเวอร์เกมก่อนเปลี่ยนบัญชี GM');const p=panel(g?'แก้บัญชี GM':'สร้าง GM จากต้นแบบ'),f=el('form'),grid=el('div',null,'form-grid two');grid.append(label('ชื่อบัญชี GM','login',g?.mlogin_id??'','text',{required:true,minLength:3,maxLength:15,pattern:'[A-Za-z0-9_]{3,15}',autocomplete:'off'}),label(g?'รหัสใหม่ (เว้นว่างเพื่อใช้เดิม)':'รหัสผ่าน GM','password','','password',{required:!g,minLength:6,maxLength:15,autocomplete:'new-password'}));f.append(grid);if(!g){const l=el('label','คัดสิทธิ์จาก GM ต้นแบบ'),sel=el('select');sel.name='templateId';sel.required=true;for(const row of gms){const o=el('option',row.mpropid+' · '+row.mlogin_id);o.value=row.mpropid;sel.append(o);}l.append(sel);f.append(l);if(!gms.length)f.append(el('div','ยังไม่มี GM ต้นแบบ เว็บจะไม่เดาค่าสิทธิ์ กรุณาตรวจข้อมูลเซิร์ฟเวอร์ก่อน','info-box warning'));}f.append(reasonLabel());const actions=el('div',null,'actions'),save=el('button','ตรวจสอบก่อนบันทึก','primary');save.type='submit';save.disabled=!g&&!gms.length;actions.append(button('ยกเลิก',gmPage,'secondary'),save);f.append(actions);f.addEventListener('submit',async e=>{e.preventDefault();formBusy(f,true);try{const data=Object.fromEntries(new FormData(f));if(!await review(g?'แก้บัญชี GM':'สร้างบัญชี GM',[['ชื่อ',g?.mlogin_id??'บัญชีใหม่',data.login],['รหัสผ่าน','ปกปิด',data.password?'ตั้งรหัสใหม่':'คงเดิม'],['สิทธิ์',g?'คงเดิม':'คัดจากต้นแบบ',g?'คงเดิม':data.templateId]],data.reason))return;await api('/api/admin/gms'+(g?'/'+g.mpropid:''),g?'PATCH':'POST',{...data,templateId:Number(data.templateId??0),editToken:g?.editToken??null});await gmPage();message('บันทึก GM แล้ว เปิดเซิร์ฟเวอร์ใหม่เพื่อโหลดบัญชี',true);}catch(e){message(e.message);}finally{formBusy(f,false);}});p.append(f);content.replaceChildren(p);}
async function userPage(){const seq=navSeq,rows=await api('/api/admin/users');if(seq!==navSeq)return;users=rows;const p=panel('บัญชีผู้ดูแลเว็บ'),top=el('div',null,'section-title');top.append(el('h3','ผู้ดูแลและขอบเขตสิทธิ์'),button('＋ เพิ่มผู้ดูแล',()=>userForm(),'primary'));p.append(top,el('p','Owner: จัดการทั้งหมด · Editor: อ่านข้อมูลและแก้ตัวละคร · Viewer: อ่านบัญชี/ตัวละครเท่านั้น','role-note'));p.append(table(['ชื่อ','สิทธิ์','สถานะ','สร้างเมื่อ',''],users.map(u=>[u.UserName,u.Role,u.Enabled?'เปิดใช้งาน':'ปิดใช้งาน',date(u.CreatedUtc),button('แก้ไข',()=>userForm(u))])));content.replaceChildren(p);}
function userForm(u){const p=panel(u?'แก้ผู้ดูแลเว็บ':'เพิ่มผู้ดูแลเว็บ'),f=el('form'),grid=el('div',null,'form-grid two');grid.append(label('ชื่อผู้ดูแล','userName',u?.UserName??'','text',{required:true,minLength:3,maxLength:32,pattern:'[A-Za-z0-9_]{3,32}'}),label(u?'รหัสใหม่ (เว้นว่างเพื่อใช้เดิม)':'รหัสแอดมิน','password','','password',{required:!u,minLength:12,maxLength:128,autocomplete:'new-password'}));f.append(grid);const role=el('label','สิทธิ์'),sel=el('select');sel.name='role';for(const [id,text]of [['viewer','Viewer — อ่านข้อมูล'],['editor','Editor — แก้ตัวละคร'],['owner','Owner — จัดการทั้งหมด']]){const o=el('option',text);o.value=id;sel.append(o);}sel.value=u?.Role??'viewer';role.append(sel);const enabled=el('label',null,'checkline'),check=el('input');check.type='checkbox';check.name='enabled';check.checked=u?.Enabled??true;enabled.append(check,document.createTextNode('เปิดใช้งานบัญชี'));f.append(role,enabled,reasonLabel());const actions=el('div',null,'actions'),save=el('button','ตรวจสอบก่อนบันทึก','primary');save.type='submit';actions.append(button('ยกเลิก',userPage,'secondary'),save);f.append(actions);f.addEventListener('submit',async e=>{e.preventDefault();formBusy(f,true);try{const data=Object.fromEntries(new FormData(f));if(!await review('สิทธิ์ผู้ดูแลเว็บ',[['ชื่อ',u?.UserName??'บัญชีใหม่',data.userName],['สิทธิ์',u?.Role??'—',data.role],['สถานะ',u?.Enabled??'—',check.checked?'เปิด':'ปิด'],['รหัสผ่าน','ปกปิด',data.password?'ตั้งใหม่':'คงเดิม']],data.reason))return;await api('/api/admin/users'+(u?'/'+u.Id:''),u?'PATCH':'POST',{...data,enabled:check.checked});await userPage();message('บันทึกผู้ดูแลแล้ว session เก่าของบัญชีที่แก้จะใช้ไม่ได้',true);}catch(e){message(e.message);}finally{formBusy(f,false);}});p.append(f);content.replaceChildren(p);}
async function audit(){const seq=navSeq,rows=await api('/api/admin/audit');if(seq!==navSeq)return;const p=panel('100 รายการล่าสุด');p.append(table(['เวลา','ผู้ทำ','งาน / เป้าหมาย','เหตุผล','ค่าที่เปลี่ยน'],rows.map(r=>{const d=el('details');d.append(el('summary','ดูค่าก่อน–หลัง'));for(const [title,json]of [['ก่อน',r.BeforeJson],['หลัง',r.AfterJson]]){d.append(el('strong',title));let str=json??'—';try{str=JSON.stringify(JSON.parse(json),null,2);}catch{}d.append(el('pre',str));}return[date(r.CreatedUtc),r.Actor,r.Action+' / '+r.Target,r.Reason,d];})));content.replaceChildren(p);}
document.querySelectorAll('#navigation button').forEach(b=>b.addEventListener('click',()=>run(()=>go(b.dataset.tab))));$('#logout').addEventListener('click',()=>run(async()=>{await api('/api/admin/logout','POST',{});location.assign('/admin/login');}));
run(async()=>{const responses=await Promise.all([api('/api/csrf'),api('/api/admin/me')]);csrf=responses[0].token;me=responses[1];$('#identity').textContent=me.name+' · '+me.role+(me.testing?' · ฐานข้อมูลทดสอบ':'');document.querySelectorAll('[data-owner]').forEach(n=>n.hidden=me.role!=='owner');await go('dashboard');});
