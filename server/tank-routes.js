import { Router } from 'express';
import { getState, sendCommand, isMqttConnected } from './mqtt.js';
const router = Router();
const fail = (res, status, error) => res.status(status).json({ success: false, error });
function ready(res) { if (!isMqttConnected()) { fail(res, 503, 'MQTT STB belum terhubung ke broker.'); return false; } if (!getState().espOnline || !getState().megaOnline) { fail(res, 503, 'ESP32 atau Arduino Mega sedang offline.'); return false; } return true; }
router.get('/', (_req, res) => { res.set('Cache-Control','no-store'); const s = getState(); res.json({ success:true, ...s.tank, online:s.espOnline && s.megaOnline, espOnline:s.espOnline, megaOnline:s.megaOnline, updatedAt:s.tank.updatedAt || null }); });
router.post('/pump', (req,res) => { const { on }=req.body||{}; if(typeof on!=='boolean') return fail(res,400,'Field on harus boolean.'); if(!ready(res)) return; return res.json(sendCommand('tank/command/pump',on?'1':'0')); });
router.post('/auto', (req,res) => { const { on }=req.body||{}; if(typeof on!=='boolean') return fail(res,400,'Field on harus boolean.'); if(!ready(res)) return; return res.json(sendCommand('tank/command/auto',on?'1':'0')); });
router.post('/limits', (req,res) => { const low=Number(req.body?.low), high=Number(req.body?.high); if(!Number.isInteger(low)||!Number.isInteger(high)||low<5||high>95||high-low<10) return fail(res,400,'Batas tidak valid: low minimal 5, high maksimal 95, dan jarak minimal 10.'); if(!ready(res)) return; return res.json(sendCommand('tank/command/limits',`${low},${high}`)); });
export default router;
