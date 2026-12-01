import { getState } from './mqtt.js';
import { pushAlert } from './alerts.js';
const MONITOR_MS = Math.max(2000, Number(process.env.TANK_MONITOR_MS || 5000));
const REMIND_MS = Math.max(1, Number(process.env.TANK_ALERT_REMIND_MIN || 30)) * 60000;
let lastZone='unknown', lastAlertAt=0, timer=null;
export function classifyTank(s, prev='normal') {
  if(!s.online) return 'offline'; if(s.level===null||s.level===undefined) return 'unknown'; if(s.level<0) return 'sensor_error';
  const low=s.low??20, high=s.high??90, critical=Number(process.env.TANK_ALERT_CRITICAL||10), margin=Number(process.env.TANK_ALERT_LOW_MARGIN||5), h=Number(process.env.TANK_ALERT_HYSTERESIS||3);
  let z=s.level<=critical?'critical':s.level<=low+margin?'low':s.level>=high?'full':'normal';
  if(prev==='critical'&&z==='low'&&s.level<=critical+h)return 'critical';
  if(prev==='low'&&z==='normal'&&s.level<=low+margin+h)return 'low';
  if(prev==='full'&&z==='normal'&&s.level>=high-h)return 'full'; return z;
}
export async function readTankStatus(){const s=getState(); return {...s.tank,online:s.espOnline&&s.megaOnline};}
export async function checkTank(){const s=await readTankStatus(); const next=classifyTank(s,lastZone==='unknown'?'normal':lastZone); const changed=next!==lastZone; const alert=changed&&['critical','low','full','sensor_error'].includes(next)||(!changed&&Date.now()-lastAlertAt>REMIND_MS&&['critical','low'].includes(next)); lastZone=next; if(alert){lastAlertAt=Date.now(); const msg=next==='critical'?`Air tangki kritis: ${s.level}%.`:next==='low'?`Air tangki rendah: ${s.level}%.`:next==='full'?`Tangki mencapai ${s.level}%.`:next==='sensor_error'?'Sensor level tangki bermasalah.':'Status tangki berubah.'; pushAlert({kind:next,level:s.level,text:msg});}}
export function startTankMonitor(){if(timer)return; timer=setInterval(()=>checkTank().catch(e=>console.error('[TANK MONITOR]',e.message)),MONITOR_MS); checkTank().catch(()=>{}); console.log(`[TANK MONITOR] lokal, interval ${MONITOR_MS} ms`);}
