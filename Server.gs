const V2 = { max: 5*1024*1024, quota: 1024*1024*1024 };
function setup() {
  const p=PropertiesService.getScriptProperties();
  if(!p.getProperty('V2_FOLDER')) p.setProperty('V2_FOLDER',DriveApp.createFolder('LevelShare_v2_private').getId());
  if(!p.getProperty('V2_SECRET')) p.setProperty('V2_SECRET',Utilities.getUuid()+Utilities.getUuid());
  if(!p.getProperty('ADMIN_KEY')) p.setProperty('ADMIN_KEY',Utilities.getUuid()+Utilities.getUuid());
  console.log('LevelShare ready');
}
function out(x){return ContentService.createTextOutput(JSON.stringify(x)).setMimeType(ContentService.MimeType.JSON);}
function doGet(){const p=PropertiesService.getScriptProperties();return out({success:true,...serviceStatus_(p)});}
function mac(id,creator,password){return Utilities.computeHmacSha256Signature(JSON.stringify([id,creator,password]),PropertiesService.getScriptProperties().getProperty('V2_SECRET')).map(x=>('0'+(x&255).toString(16)).slice(-2)).join('');}
function doPost(e){
  let lock;
  try {
    const p=PropertiesService.getScriptProperties();
    if(!p.getProperty('V2_FOLDER')||!p.getProperty('V2_SECRET')) return out({success:false,error:'RUN_SETUP'});
    if(!e.postData||e.postData.contents.length>V2.max*2+4096) return out({success:false,error:'REQUEST_TOO_LARGE'});
    const b=JSON.parse(e.postData.contents), creator=typeof b.creator==='string'?b.creator.trim():'';
    const folder=DriveApp.getFolderById(p.getProperty('V2_FOLDER'));
    lock=LockService.getScriptLock(); if(!lock.tryLock(10000)) return out({success:false,error:'BUSY'});
    if(b.action==='admin') {
      const result=adminAction_(b,p,folder);
      if(result.success && !['list','control','logs'].includes(b.op)) audit_(p,'admin',b.op,b.id||b.user||'');
      return out(result);
    }
    if(b.action==='serverStatus') return out({success:true,...serviceStatus_(p)});
    if(p.getProperty('MAINTENANCE')==='1') return out({success:false,error:'MAINTENANCE: '+(p.getProperty('MAINT_MESSAGE')||'Try again later')});
    const actor=typeof b.actor==='string'?b.actor.trim():'';
    if(!actor||actor.length>64||b.client!==5) return out({success:false,error:'UPDATE_REQUIRED: LevelShare v5'});
    if(banned_(p,actor) && b.action!=='status') return out({success:false,error:'USER_BANNED'});
    if(b.action==='upload' && actor.toLowerCase()!==creator.toLowerCase()) return out({success:false,error:'ACCOUNT_MISMATCH'});
    if(b.protocol===3 && ['change','delete','status'].includes(b.action)) {
      if(typeof b.id!=='string'||!/^[A-F0-9]{16}$/.test(b.id)||typeof b.owner!=='string'||b.owner.length!==64) return out({success:false,error:'INVALID_CREDENTIALS'});
      const files=folder.getFilesByName(b.id+'.json'); if(!files.hasNext()) return out(b.action==='status'?{success:true,exists:false}:{success:false,error:'INVALID_CREDENTIALS'});
      const file=files.next(), r=JSON.parse(file.getBlob().getDataAsString());
      if(banned_(p,actor)||banned_(p,r.creator))return out({success:false,error:'USER_BANNED'});
      if(!r.ownerHash||r.ownerHash!==mac(r.id,'owner',b.owner)) return out({success:false,error:'INVALID_CREDENTIALS'});
      if(b.action==='status')return out({success:true,exists:true,name:r.name,passwordValid:r.auth===mac(r.id,r.creator,b.password||'')});
      const old=file.getSize(), used=Number(p.getProperty('V2_USED')||0);
      if(b.action==='delete'){file.setTrashed(true);audit_(p,actor,'delete',r.id);p.setProperty('V2_USED',String(Math.max(0,used-old)));return out({success:true});}
      if(typeof b.newPassword!=='string'||b.newPassword.length<8||b.newPassword.length>128) return out({success:false,error:'INVALID_FIELDS'});
      audit_(p,actor,'change_password',r.id);r.auth=mac(r.id,r.creator,b.newPassword); const raw=JSON.stringify(r); file.setContent(raw);p.setProperty('V2_USED',String(Math.max(0,used-old)+Utilities.newBlob(raw).getBytes().length));return out({success:true});
    }
    if(![2,3].includes(b.protocol)||!creator||creator.length>64||typeof b.password!=='string'||b.password.length<8||b.password.length>128) return out({success:false,error:'INVALID_FIELDS'});
    if(b.action==='upload'){
      if(typeof b.name!=='string'||!b.name||b.name.length>100||typeof b.levelData!=='string'||!b.levelData) return out({success:false,error:'INVALID_LEVEL'});
      const id=Utilities.getUuid().replace(/-/g,'').slice(0,16).toUpperCase();
      if(folder.getFilesByName(id+'.json').hasNext()) return out({success:false,error:'RETRY'});
      const record={id,creator,name:b.name,levelData:b.levelData,auth:mac(id,creator,b.password),createdAt:new Date().toISOString()};
      const owner=(Utilities.getUuid()+Utilities.getUuid()).replace(/-/g,'');
      if(b.protocol===3){record.ownerHash=mac(id,'owner',owner);record.songID=Number.isSafeInteger(b.songID)?b.songID:0;record.audioTrack=Number.isSafeInteger(b.audioTrack)?b.audioTrack:0;}
      const raw=JSON.stringify(record), size=Utilities.newBlob(raw).getBytes().length, used=Number(p.getProperty('V2_USED')||0);
      if(size>V2.max||used+size>V2.quota) return out({success:false,error:'STORAGE_LIMIT'});
      folder.createFile(id+'.json',raw,MimeType.PLAIN_TEXT);p.setProperty('V2_USED',String(used+size));
      audit_(p,actor,'upload',id);return out({success:true,id,creator,owner:b.protocol===3?owner:undefined});
    }
    if(b.action==='download'){
      const id=typeof b.id==='string'?b.id.trim().toUpperCase():'';
      if(!/^[A-F0-9]{16}$/.test(id)) return out({success:false,error:'INVALID_CREDENTIALS'});
      const files=folder.getFilesByName(id+'.json'); if(!files.hasNext()) return out({success:false,error:'INVALID_CREDENTIALS'});
      const r=JSON.parse(files.next().getBlob().getDataAsString());
      if(banned_(p,r.creator)) return out({success:false,error:'INVALID_CREDENTIALS'});
      if(r.auth!==mac(id,creator,b.password)) return out({success:false,error:'INVALID_CREDENTIALS'});
      audit_(p,actor,'download',id);return out({success:true,level:{name:r.name,levelData:r.levelData,songID:r.songID||0,audioTrack:r.audioTrack||0}});
    }
    return out({success:false,error:'INVALID_ACTION'});
  }catch(err){console.error(String(err));return out({success:false,error:'SERVER_ERROR'});}
  finally{if(lock&&lock.hasLock())lock.releaseLock();}
}

// Run manually in the Apps Script editor as owner. Never exposed through doPost.
function adminExport(){
 const p=PropertiesService.getScriptProperties(), folder=DriveApp.getFolderById(p.getProperty('V2_FOLDER'));
 const sheet=SpreadsheetApp.create('LevelShare Admin '+new Date().toISOString());
 const rows=[['ID','Creator','Level','Created','Song ID','Audio track','Manageable']];
 const safe=x=>"'"+String(x??'');
 const files=folder.getFiles();while(files.hasNext()){const f=files.next();if(!f.getName().endsWith('.json'))continue;try{const r=JSON.parse(f.getBlob().getDataAsString());rows.push([safe(r.id),safe(r.creator),safe(r.name),safe(r.createdAt),r.songID||0,r.audioTrack||0,!!r.ownerHash]);}catch(e){console.warn(f.getName());}}
 sheet.getSheets()[0].getRange(1,1,rows.length,7).setValues(rows);sheet.getSheets()[0].setFrozenRows(1);console.log(sheet.getUrl());
}

function adminAction_(b,p,folder){
 if(!p.getProperty('ADMIN_KEY')||b.key!==p.getProperty('ADMIN_KEY'))return {success:false,error:'UNAUTHORIZED'};
 const control=control_(b,p,folder);if(control)return control;
 const rows=[], files=folder.getFiles();let used=0,skipped=0;
 while(files.hasNext()){const f=files.next();used+=f.getSize();try{const r=JSON.parse(f.getBlob().getDataAsString());if(!/^[A-F0-9]{16}$/.test(r.id)||f.getName()!==r.id+'.json')throw Error('format');rows.push({id:r.id,name:r.name,creator:r.creator,createdAt:r.createdAt,songID:r.songID||0,audioTrack:r.audioTrack||0,size:f.getSize()});}catch(e){skipped++;}}
 if(b.op==='list'||b.op==='recount'){if(b.op==='recount')p.setProperty('V2_USED',String(used));return {success:true,rows,used,skipped,folder:folder.getName(),storedUsed:Number(p.getProperty('V2_USED')||0)};}
 if(!/^[A-F0-9]{16}$/.test(b.id)||!rows.some(r=>r.id===b.id))return {success:false,error:'NOT_FOUND'};
 const f=folder.getFilesByName(b.id+'.json').next(),r=JSON.parse(f.getBlob().getDataAsString()),old=f.getSize();
 if(b.op==='delete'){f.setTrashed(true);p.setProperty('V2_USED',String(Math.max(0,used-old)));return {success:true};}
 if(b.op==='export')return {success:true,level:{id:r.id,name:r.name,creator:r.creator,levelData:r.levelData,songID:r.songID||0,audioTrack:r.audioTrack||0}};
 if(b.op!=='edit')return {success:false,error:'INVALID_ACTION'};
 if(typeof b.name!=='string'||!b.name.trim()||b.name.length>100||!Number.isSafeInteger(b.songID)||b.songID<0||!Number.isSafeInteger(b.audioTrack)||b.audioTrack<0)return {success:false,error:'INVALID_FIELDS'};
 if(b.password){if(typeof b.password!=='string'||b.password.length<8||b.password.length>128)return {success:false,error:'INVALID_PASSWORD'};r.auth=mac(r.id,r.creator,b.password);}
 r.name=b.name.trim();r.songID=b.songID;r.audioTrack=b.audioTrack;
 const raw=JSON.stringify(r),size=Utilities.newBlob(raw).getBytes().length;if(size>V2.max||used-old+size>V2.quota)return {success:false,error:'STORAGE_LIMIT'};
 f.setContent(raw);p.setProperty('V2_USED',String(used-old+size));return {success:true};
}

function serviceStatus_(p){return {version:'5.2.0',status:p.getProperty('MAINTENANCE')==='1'?'maintenance':'online',message:p.getProperty('MAINT_MESSAGE')||'',used:Number(p.getProperty('V2_USED')||0),quota:V2.quota,checkedAt:new Date().toISOString()};}
function bans_(p){return JSON.parse(p.getProperty('BANS_V5')||'[]');}
function banned_(p,user){return bans_(p).some(x=>x.user.toLowerCase()===String(user).toLowerCase()&&(x.pending||!x.until||x.until>Date.now()));}
function audit_(p,actor,op,target){try{const key='AUDIT_V5',a=JSON.parse(p.getProperty(key)||'[]');a.unshift({at:new Date().toISOString(),actor:String(actor).slice(0,64),op:String(op).slice(0,40),target:String(target).slice(0,64)});while(a.length>50||Utilities.newBlob(JSON.stringify(a)).getBytes().length>8000)a.pop();p.setProperty(key,JSON.stringify(a));}catch(e){console.error('Audit write failed');}}
function control_(b,p,folder){
 if(b.op==='control')return {success:true,...serviceStatus_(p),bans:bans_(p)};
 if(b.op==='logs')return {success:true,logs:JSON.parse(p.getProperty('AUDIT_V5')||'[]')};
 if(b.op==='maintenance'){if(typeof b.enabled!=='boolean')return {success:false,error:'INVALID_FIELDS'};p.setProperties({MAINTENANCE:b.enabled?'1':'0',MAINT_MESSAGE:String(b.message||'').slice(0,200)});return {success:true};}
 if(['ban','unban'].includes(b.op)){
   const user=String(b.user||'').trim(), norm=user.toLowerCase();
   if(!user||user.length>64)return {success:false,error:'INVALID_USER'};
   const all=bans_(p), previous=all.find(x=>x.user.toLowerCase()===norm), a=all.filter(x=>x.user.toLowerCase()!==norm);
   if(b.op==='unban' && previous && previous.pending)return {success:false,error:'PURGE_PENDING: retry BAN before unban'};
   if(b.op==='unban'){p.setProperty('BANS_V5',JSON.stringify(a));return {success:true};}
   if(b.confirmPurge!==true)return {success:false,error:'PURGE_CONFIRMATION_REQUIRED'};
   const hours=Number(b.hours);if(!Number.isFinite(hours)||hours<0||hours>8760)return {success:false,error:'INVALID_DURATION'};
   const entry={user,reason:String(b.reason||'').slice(0,120),until:hours?Date.now()+hours*3600000:0,pending:true};
   a.push(entry);const raw=JSON.stringify(a);if(Utilities.newBlob(raw).getBytes().length>8000)return {success:false,error:'BAN_LIST_FULL'};
   // Persist the block before touching files; a partial purge remains blocked.
   p.setProperty('BANS_V5',raw);audit_(p,'admin','purge_started',user);
   let deleted=0,failed=0,unreadable=0;
   const files=folder.getFiles();while(files.hasNext()){
     const f=files.next();if(!/^[A-F0-9]{16}\.json$/.test(f.getName()))continue;
     let r;try{r=JSON.parse(f.getBlob().getDataAsString());if(typeof r.creator!=='string'||r.id+'.json'!==f.getName())throw Error('format');}catch(e){unreadable++;continue;}
     if(r.creator.trim().toLowerCase()!==norm)continue;
     try{f.setTrashed(true);deleted++;}catch(e){failed++;}
   }
   let used=0;const remaining=folder.getFiles();while(remaining.hasNext())used+=remaining.next().getSize();p.setProperty('V2_USED',String(used));
   entry.pending=failed>0||unreadable>0;p.setProperty('BANS_V5',JSON.stringify(a));
   audit_(p,'admin',entry.pending?'purge_incomplete':'purge_complete',user);
   return {success:true,deleted,failed,unreadable,pending:entry.pending};
 }

 return null;
}
