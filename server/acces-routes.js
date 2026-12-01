import { Router } from 'express';
import { getState, sendCommand, getRecentEvents } from './mqtt.js';
import { requireUser } from './auth.js';
const router=Router();
const doors=[{id:'gerbang_depan',name:'Gerbang Depan'},{id:'pintu_utama',name:'Pintu Utama'},{id:'pintu_kamar',name:'Pintu Kamar'},{id:'pintu_belakang',name:'Pintu Belakang'}];
export const ACCESS_DOORS=Object.fromEntries(doors.map(d=>[d.id,d]));
export class AccessError extends Error{constructor(status,message){super(message);this.status=status;}}
function online(){const s=getState();return s.espOnline&&s.megaOnline;}
export async function readAccessStatus(){const s=getState();return{online:online(),reason:!s.espOnline?'esp':(!s.megaOnline?'mega':null),doors:Object.fromEntries(doors.map((d,i)=>[d.id,s.doors[i]])),rfidBlocked:s.rfidBlocked,history:getRecentEvents(30).map(e=>{const a=String(e.payload).split('|');return {at:e.created_at,text:a.length>=5?`${a[2]||a[1]} → ${a[3]}: ${a[4]}`:e.payload,source:'rfid'};})};}
export async function sendDoorCommand(door,open){const d=ACCESS_DOORS[door];if(!d)throw new AccessError(400,'Pintu tidak dikenal.');if(typeof open!=='boolean')throw new AccessError(400,'Field open harus boolean.');if(!online())throw new AccessError(503,'ESP32 atau Mega offline.');const i=doors.findIndex(x=>x.id===door);sendCommand(`access/command/door/${i}`,open?'1':'0');return{door,name:d.name,open};}
export async function sendLockAll(){if(!online())throw new AccessError(503,'Perangkat akses offline.');for(let i=0;i<4;i++)sendCommand(`access/command/door/${i}`,'0');return{success:true};}
export async function sendRfidMode(blocked){if(typeof blocked!=='boolean')throw new AccessError(400,'Field blocked harus boolean.');if(!online())throw new AccessError(503,'Perangkat akses offline.');sendCommand('access/command/rfid-blocked',blocked?'1':'0');return{success:true,blocked};}
router.use(requireUser);
const handle=(res,e)=>res.status(e.status||500).json({success:false,error:e.message||'Kesalahan server.'});
router.get('/',async(_req,res)=>{res.set('Cache-Control','no-store');res.json({success:true,...await readAccessStatus()});});
router.post('/door',async(req,res)=>{try{res.json({success:true,...await sendDoorCommand(req.body?.door,req.body?.open)});}catch(e){handle(res,e);}});
router.post('/lock-all',async(_req,res)=>{try{res.json(await sendLockAll());}catch(e){handle(res,e);}});
router.post('/rfid-mode',async(req,res)=>{try{res.json(await sendRfidMode(req.body?.blocked));}catch(e){handle(res,e);}});
export default router;
