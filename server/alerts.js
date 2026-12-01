import { Router } from 'express';
import { requireUser } from './auth.js';
const MAX=50, alerts=[], listeners=new Set(); let id=0;
export function pushAlert({kind,level=null,text}){const a={id:++id,at:new Date().toISOString(),kind,level,text};alerts.unshift(a);if(alerts.length>MAX)alerts.pop();console.log('[ALERT]',kind,text);for(const fn of listeners)Promise.resolve().then(()=>fn(a)).catch(e=>console.error(e.message));return a;}
export function onAlert(fn){listeners.add(fn);return()=>listeners.delete(fn);}
export function listAlerts(after=0){return alerts.filter(a=>a.id>after);}
const router=Router();router.use(requireUser);router.get('/',(req,res)=>res.json({success:true,alerts:listAlerts(Number(req.query.after)||0)}));export default router;
