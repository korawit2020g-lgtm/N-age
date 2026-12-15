'use strict';
let csrf;
const message=document.querySelector('#message');
function show(text,good=false){message.textContent=text;message.className='message show'+(good?' good':'');}
async function init(){const r=await fetch('/api/csrf',{credentials:'same-origin'});if(!r.ok)throw Error('เชื่อมต่อเว็บไซต์ไม่สำเร็จ');csrf=(await r.json()).token;const info=await fetch('/api/public/info');if(info.ok&&(await info.json()).testing&&!document.querySelector('#qa-note')){const note=document.createElement('div');note.id='qa-note';note.className='info-box warning';note.textContent='ตัวอย่างเว็บ · ใช้ฐานข้อมูลสำเนาสำหรับทดสอบ ไม่ใช่เซิร์ฟเวอร์เกมจริง';document.querySelector('.entry-card').prepend(note);}}
document.querySelectorAll('.reveal').forEach(b=>b.addEventListener('click',()=>{const i=b.parentElement.querySelector('input');i.type=i.type==='password'?'text':'password';b.textContent=i.type==='password'?'แสดง':'ซ่อน';}));
const form=document.querySelector('form');
form.addEventListener('submit',async e=>{e.preventDefault();const button=form.querySelector('button[type=submit]');button.disabled=true;message.className='message';
try{if(!csrf)await init();const body=Object.fromEntries(new FormData(form));const url=document.body.dataset.page==='login'?'/api/admin/login':'/api/register';
const send=async()=>{const r=await fetch(url,{method:'POST',credentials:'same-origin',headers:{'Content-Type':'application/json','X-CSRF-TOKEN':csrf},body:JSON.stringify(body)});let data={};try{data=await r.json();}catch{}return{r,data};};
let {r,data}=await send();
// Expired/rotated antiforgery token (e.g. tab left open or session cookie changed): fetch a fresh token and retry exactly once.
if(r.status===400&&data.code==='csrf'){csrf=null;await init();({r,data}=await send());}
if(!r.ok)throw Error(data.error||(r.status===429?'ลองหลายครั้งเกินไป กรุณารอ 15 นาที':'ไม่สามารถทำรายการได้'));
if(document.body.dataset.page==='login'){location.assign('/admin');return;}show(data.message,true);form.reset();document.querySelector('#success-panel').hidden=false;
}catch(err){show(err.message);}finally{button.disabled=false;}});
document.querySelector('#another')?.addEventListener('click',()=>{document.querySelector('#success-panel').hidden=true;message.className='message';form.querySelector('input').focus();});
init().catch(e=>show(e.message));
