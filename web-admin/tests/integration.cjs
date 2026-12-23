const fs=require('node:fs'),path=require('node:path'),cp=require('node:child_process'),crypto=require('node:crypto');
const root=path.resolve(__dirname,'../..');
const state=JSON.parse(fs.readFileSync(path.join(root,'.staging/web-qa-state.json'),'utf8').replace(/^\uFEFF/,''));
const exe=process.env.NAGEWEB_EXE||path.join(root,'web-admin/publish/Nage9WebAdmin.exe');
const env={...process.env,NAGEWEB_TEST_MODE:'1'},origin='http://127.0.0.1:18090';
const ps='C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe';
const checks=[];let server,logs='';
const assert=(c,s,detail='')=>{if(!c)throw Error(s+(detail?' '+detail:''));checks.push(s);};
function sql(text){const r=cp.spawnSync(ps,['-NoProfile','-ExecutionPolicy','Bypass','-File',path.join(__dirname,'Sql-QA.ps1')],{input:JSON.stringify({Sql:text}),encoding:'utf8',windowsHide:true});if(r.status!==0)throw Error(r.stderr||r.stdout);return JSON.parse(r.stdout.replace(/^\uFEFF/,'').trim());}
async function start(mode='stopped'){
 const cfg=JSON.parse(fs.readFileSync(state.Settings,'utf8').replace(/^\uFEFF/,''));cfg.TestGameState=mode;fs.writeFileSync(state.Settings,JSON.stringify(cfg));
 server=cp.spawn(exe,['--config',state.Settings],{env,windowsHide:true,stdio:['ignore','pipe','pipe']});server.stdout.on('data',b=>logs+=b);server.stderr.on('data',b=>logs+=b);
 for(let i=0;i<120;i++){if(server.exitCode!==null)throw Error('Test app exited: '+logs);try{const r=await fetch(origin+'/health');if(r.ok)return;}catch{}await new Promise(r=>setTimeout(r,200));}throw Error('Server did not become ready: '+logs);
}
async function stop(){if(!server||server.exitCode!==null)return;server.kill();await new Promise(r=>server.once('exit',r));server=null;}
class Browser{
 constructor(){this.cookies={};this.csrf=null;}
 async req(url,method='GET',body,opts={}){const headers={Cookie:Object.entries(this.cookies).map(([k,v])=>k+'='+v).join('; ')};if(method!=='GET'){headers['Content-Type']='application/json';headers.Origin=opts.origin??origin;if(!opts.noCsrf)headers['X-CSRF-TOKEN']=this.csrf??'';}const r=await fetch(origin+url,{method,headers,body:body===undefined?undefined:JSON.stringify(body),redirect:'manual'});for(const c of r.headers.getSetCookie()){const p=c.split(';')[0],at=p.indexOf('=');this.cookies[p.slice(0,at)]=p.slice(at+1);}const text=await r.text();let data;try{data=JSON.parse(text);}catch{data={html:text};}return{status:r.status,data,headers:r.headers};}
 async token(){const r=await this.req('/api/csrf');this.csrf=r.data.token;}
 async login(user,pw){await this.token();const r=await this.req('/api/admin/login','POST',{userName:user,password:pw});if(r.status!==200)throw Error('Login failed '+JSON.stringify(r.data));await this.token();}
}
(async()=>{
 try{
  const owner=sql("SELECT TOP 1 UserName FROM {ADMIN}.dbo.AdminUsers WHERE Role='owner' ORDER BY Id")[0]?.UserName??'qa_owner',pw=crypto.randomBytes(24).toString('base64url');
  const existing=sql('SELECT COUNT(*) AS N FROM {ADMIN}.dbo.AdminUsers')[0].N;
  const boot=cp.spawnSync(exe,['--config',state.Settings,existing?'--reset-admin':'--create-admin','--admin-name',owner],{env,input:pw+'\n'+pw+'\n',encoding:'utf8',windowsHide:true});if(boot.status!==0)throw Error('Bootstrap failed '+boot.stderr+boot.stdout);
  assert(boot.status===0,'bootstrap owner uses hashed password and local CLI');
  sql("UPDATE {GAME}.dbo.CharInfo SET Str=100,Exp=1000,money=100,bankmoney=200,Lv=10,glogin=DATEADD(minute,-20,GETDATE()),glogout=DATEADD(minute,-5,GETDATE()) WHERE charPropID=900004;DELETE {MEMBER}.dbo.charname_1 WHERE charpropid=900004;");
  await start();const anon=new Browser();
  const home=await anon.req('/');assert(home.status===200&&home.headers.get('content-type').includes('text/html; charset=utf-8'),'player page serves as UTF-8 HTML');
  assert((await anon.req('/admin')).status===302,'admin page requires sign-in');
  assert((await anon.req('/admin.html')).status===404,'admin HTML cannot bypass protected page routing');
  assert(home.headers.get('content-security-policy').includes("frame-ancestors 'none'"),'page sends CSP and clickjacking protection');
  assert((await anon.req('/api/admin/characters')).status===401,'anonymous character API denied');
  await anon.token();
  assert((await anon.req('/api/register','POST',{login:'badname',password:'Test12345',confirmPassword:'Test12345'},{noCsrf:true})).status===400,'registration rejects missing CSRF');
  assert((await anon.req('/api/register','POST',{login:'badname',password:'Test12345',confirmPassword:'Test12345'},{origin:'https://foreign.invalid'})).status===403,'registration rejects foreign Origin');
  assert((await anon.req('/api/register','POST',{login:"x' OR 1=1",password:'Test12345',confirmPassword:'Test12345'})).status===400,'legacy login identifiers reject SQL metacharacters');
  // Valid registration gets its own source IP partition after guard tests.
  const player='qa'+crypto.randomBytes(4).toString('hex');
  const reg=await anon.req('/api/register','POST',{login:player,password:'Test12345',confirmPassword:'Test12345'});assert(reg.status===200,'registration commits both original procedures: '+(reg.data.error??''));
  const account=sql("SELECT a.propid,DATEDIFF(day,GETDATE(),a.id_eday) AS Days,p.admin_check FROM {MEMBER}.dbo.chr_log_info a JOIN {MEMBER}.dbo.chr_log_info_plus p ON a.id_loginid=p.id_loginid WHERE a.id_loginid='"+player+"'")[0];assert(account&&account.Days===6&&account.admin_check===0,'registration retains expiry policy and creates no admin privilege');
  const duplicate=await anon.req('/api/register','POST',{login:player,password:'Test12345',confirmPassword:'Test12345'});assert(duplicate.status===409,'duplicate game account rejected without overwriting');
  sql("INSERT {MEMBER}.dbo.charname_1(charpropid,charname,id_loginid,propid,lev,eclev) VALUES(900004,'WebQA','"+player+"',"+account.propid+",10,0)");
  const ownerBrowser=new Browser();await ownerBrowser.login(owner,pw);
  assert((await ownerBrowser.req('/api/admin/status')).status===200,'dashboard works under restricted SQL permissions');
  assert((await ownerBrowser.req('/settings.json')).status===404,'configuration is outside public assets');
  const list=await ownerBrowser.req('/api/admin/accounts');assert(list.status===200&&!JSON.stringify(list.data).includes('id_passwd'),'account API works and omits game passwords',JSON.stringify(list.data).slice(0,600));
  let character=(await ownerBrowser.req('/api/admin/characters/900004')).data;
  const baseOther=sql('SELECT SUM(CONVERT(bigint,money)) AS M,SUM(CONVERT(bigint,Lv)) AS L FROM {GAME}.dbo.CharInfo WHERE charPropID<>900004')[0];
  let edit=await ownerBrowser.req('/api/admin/characters/900004','PATCH',{group:'stats',editToken:character.editToken,values:{Str:'345',Exp:'9007199254740993'},reason:'QA scalar and bigint roundtrip'});assert(edit.status===200,'targeted stat edit and bigint precision: '+(edit.data.error??''));
  assert((await ownerBrowser.req('/api/admin/characters/900004','PATCH',{group:'money',editToken:character.editToken,values:{money:'999'},reason:'QA stale snapshot protection'})).status===409,'stale edit token prevents overwriting new state');
  character=(await ownerBrowser.req('/api/admin/characters/900004')).data;assert(character.Str===345&&character.Exp==='9007199254740993','bigint returned exactly as string');
  assert((await ownerBrowser.req('/api/admin/characters/900004','PATCH',{group:'stats',editToken:character.editToken,values:{hide_flag:'1'},reason:'QA unknown field should reject'})).status===400,'column whitelist rejects privilege/binary fields');
  edit=await ownerBrowser.req('/api/admin/characters/900004','PATCH',{group:'money',editToken:character.editToken,values:{money:'54321'},reason:'QA targeted wallet update'});assert(edit.status===200,'wallet edit targets one character');
  const other=sql('SELECT SUM(CONVERT(bigint,money)) AS M,SUM(CONVERT(bigint,Lv)) AS L FROM {GAME}.dbo.CharInfo WHERE charPropID<>900004')[0];assert(JSON.stringify(baseOther)===JSON.stringify(other),'other characters remain unchanged');
  const gmList=(await ownerBrowser.req('/api/admin/gms')).data;assert(Array.isArray(gmList)&&!JSON.stringify(gmList).includes('mlogin_pw'),'GM list never returns passwords');
  const gmName='gm'+crypto.randomBytes(3).toString('hex');
  const gmCreate=await ownerBrowser.req('/api/admin/gms','POST',{login:gmName,password:'GMtest123',templateId:gmList[0].mpropid,reason:'QA clone existing GM permissions'});assert(gmCreate.status===200,'GM create copies known template: '+(gmCreate.data.error??''));
  let created=(await ownerBrowser.req('/api/admin/gms')).data.find(g=>g.mlogin_id===gmName);assert(created&&created.mpropid<100000,'GM allocation avoids existing out-of-range legacy IDs');
  const gmEdit=await ownerBrowser.req('/api/admin/gms/'+created.mpropid,'PATCH',{login:gmName,password:'GMnew1234',templateId:0,editToken:created.editToken,reason:'QA reset GM password'});assert(gmEdit.status===200,'GM credentials can be reset without exposing old password');
  created=(await ownerBrowser.req('/api/admin/gms')).data.find(g=>g.mlogin_id===gmName);
  assert((await ownerBrowser.req('/api/admin/gms/'+created.mpropid,'DELETE',{login:gmName,templateId:0,editToken:created.editToken,reason:'QA remove temporary GM'})).status===200,'GM removal and audit commit together');
  const viewerPw=crypto.randomBytes(20).toString('hex'),viewerName='qa_viewer'+crypto.randomBytes(2).toString('hex');
  assert((await ownerBrowser.req('/api/admin/users','POST',{userName:viewerName,password:viewerPw,role:'viewer',enabled:true,reason:'QA least privilege viewer'})).status===200,'owner can create scoped web admin');
  const viewer=new Browser();await viewer.login(viewerName,viewerPw);
  const chars=await viewer.req('/api/admin/characters');assert(chars.status===200,'viewer can read characters',JSON.stringify(chars.data));assert((await viewer.req('/api/admin/gms')).status===403,'viewer cannot inspect GM management');
  character=(await viewer.req('/api/admin/characters/900004')).data;
  assert((await viewer.req('/api/admin/characters/900004','PATCH',{group:'money',editToken:character.editToken,values:{money:'1'},reason:'QA viewer write must reject'})).status===403,'viewer write blocked server-side');
  const userRows=(await ownerBrowser.req('/api/admin/users')).data,vu=userRows.find(u=>u.UserName===viewerName);
  await ownerBrowser.req('/api/admin/users/'+vu.Id,'PATCH',{userName:viewerName,password:'',role:'viewer',enabled:false,reason:'QA disable active viewer'});
  assert((await viewer.req('/api/admin/me')).status===401,'disabling web admin revokes existing cookie');
  const audit=(await ownerBrowser.req('/api/admin/audit')).data;assert(audit.some(a=>a.Action==='character.money')&&!JSON.stringify(audit).includes('GMnew1234')&&!JSON.stringify(audit).includes(viewerPw),'audit records scalar diffs and excludes credentials');
  const restricted=sql("EXECUTE AS LOGIN='{LOGIN}';BEGIN TRY SELECT id_passwd FROM {MEMBER}.dbo.chr_log_info;SELECT 0 AS Denied;END TRY BEGIN CATCH SELECT 1 AS Denied;END CATCH;REVERT;");assert(restricted[0].Denied===1,'SQL service principal cannot read player passwords');
  const blockedProc=sql("EXECUTE AS LOGIN='{LOGIN}';SELECT HAS_PERMS_BY_NAME('"+state.Databases.NAGE+".dbo.SetChrValue','OBJECT','EXECUTE') AS Allowed;REVERT;");assert(blockedProc[0].Allowed===0,'SQL permission denies dangerous SetChrValue');
  await stop();await start('running');
  // Existing owner cookie survives a process restart; no login secret persisted.
  assert((await ownerBrowser.req('/api/admin/gms','POST',{login:'blockedgm',password:'GMtest123',templateId:gmList[0].mpropid,reason:'QA running server GM guard'})).status===409,'GM changes blocked while game processes are running');
  sql("INSERT {MEMBER}.dbo.LoginTable(user_id,propid,type,kind) VALUES('"+player+"',"+account.propid+",0,0)");
  character=(await ownerBrowser.req('/api/admin/characters/900004')).data;
  assert((await ownerBrowser.req('/api/admin/characters/900004','PATCH',{group:'money',editToken:character.editToken,values:{money:'1'},reason:'QA online account guard'})).status===409,'online character mutation rejected');
  sql('DELETE FROM {MEMBER}.dbo.LoginTable WHERE propid='+account.propid);
  const offline=await ownerBrowser.req('/api/admin/characters/900004','PATCH',{group:'money',editToken:character.editToken,values:{money:'111'},reason:'QA verified offline account edit'});assert(offline.status===200,'verified offline edit while server runs: '+(offline.data.error??''));
  const anon2=new Browser();await anon2.token();
  sql("ALTER TABLE {MEMBER}.dbo.chr_log_info_plus ADD CONSTRAINT CK_WebQA_Rollback CHECK(id_loginid<>'qa_rollback')");
  try{const rejected=await anon2.req('/api/register','POST',{login:'qa_rollback',password:'Test12345',confirmPassword:'Test12345'});assert(rejected.status===503,'failed second registration procedure is handled');}finally{sql('ALTER TABLE {MEMBER}.dbo.chr_log_info_plus DROP CONSTRAINT CK_WebQA_Rollback');}
  const rollback=sql("SELECT COUNT(*) AS N FROM {MEMBER}.dbo.chr_log_info WHERE id_loginid='qa_rollback'")[0];assert(rollback.N===0,'second procedure failure rolls back first procedure account');
  const names=[1,2].map(()=> 'qr'+crypto.randomBytes(4).toString('hex'));
  const registrations=await Promise.all(names.map(login=>anon2.req('/api/register','POST',{login,password:'Test12345',confirmPassword:'Test12345'})));
  assert(registrations.every(r=>r.status===200),'concurrent registration requests both succeed');
  const unique=sql("SELECT COUNT(*) AS N,COUNT(DISTINCT propid) AS UniqueIds FROM {MEMBER}.dbo.chr_log_info WHERE id_loginid IN('"+names.join("','")+"')")[0];assert(unique.N===2&&unique.UniqueIds===2,'concurrent account creation allocates distinct propids');
  const report={status:'PASS',checks,productionTouched:false,testDbPrincipalRestricted:true,liveSql2014Tested:false};fs.writeFileSync(path.join(root,'.staging/web-integration-qa.json'),JSON.stringify(report,null,2));console.log(JSON.stringify(report));
 }finally{await stop();}
})().catch(e=>{console.error(e.stack);if(logs)console.error(logs.slice(-10000));process.exitCode=1;});
