import 'dotenv/config';
import express from 'express';
import cors from 'cors';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { createLocalToken, getUserFromRequest } from './auth.js';
import { controlLamp, controlAllLamps, controlServo, controlWaterCannon, getHomeStatus } from './tools.js';
import { getState, isMqttConnected } from './mqtt.js';
import tankRoutes from './tank-routes.js';
import accessRoutes from './acces-routes.js';
import alertsRoutes from './alerts.js';
import { startTankMonitor } from './tank-monitor.js';
import { runAgent } from './agent.js';

const app=express();
const here=path.dirname(fileURLToPath(import.meta.url));
app.disable('x-powered-by');
app.use(cors({origin:process.env.CORS_ORIGIN||false,methods:['GET','POST'],allowedHeaders:['Content-Type','Authorization']}));
app.use(express.json({limit:'256kb'}));
app.use(express.static(path.resolve(here,'../public')));

app.post('/api/login',(req,res)=>{
  const {password}=req.body||{};
  if(!process.env.LOCAL_ADMIN_PASSWORD) return res.status(503).json({success:false,message:'LOCAL_ADMIN_PASSWORD belum diatur di .env'});
  if(typeof password!=='string'||password!==process.env.LOCAL_ADMIN_PASSWORD) return res.status(401).json({success:false,message:'Password salah.'});
  res.json({success:true,message:'Login lokal berhasil',access_token:createLocalToken(),user:{email:'admin-lokal'}});
});
app.get('/api/health',(_req,res)=>res.json({success:true,mqtt:isMqttConnected(),...getState()}));
async function requireLocalAuth(req,res,next){const user=await getUserFromRequest(req);if(!user)return res.status(401).json({success:false,message:'Silakan login lokal.'});req.user=user;next();}
app.get('/api/session',async(req,res)=>{const user=await getUserFromRequest(req);res.json({success:Boolean(user),user:user||null});});

app.post('/api/agent',requireLocalAuth,async(req,res)=>{
  try {
    const {message,history=[],source='text'}=req.body||{};
    if(typeof message!=='string'||!message.trim()) return res.status(400).json({success:false,error:'Pesan tidak boleh kosong.'});
    const reply=await runAgent(message,history,{userKey:`web:${req.user.id}`,canControlAccess:true,source:source==='voice'?'voice':'text'});
    return res.json({success:true,reply});
  } catch(e) {
    console.error('[AFNA]',e.message);
    return res.status(502).json({success:false,error:e.message||'Afna gagal menghubungi layanan AI.'});
  }
});
app.post('/api/device',requireLocalAuth,async(req,res)=>{
  try {
    const {type}=req.body||{}; let result;
    switch(type){
      case 'lamp': result=await controlLamp(req.body.lampId,req.body.state); break;
      case 'all_lamps': result=await controlAllLamps(req.body.state); break;
      case 'servo': result=await controlServo(req.body.servo,Number(req.body.angle)); break;
      case 'cannon': result=await controlWaterCannon(Number(req.body.x),Number(req.body.y)); break;
      case 'status': result=getHomeStatus(); break;
      default:return res.status(400).json({success:false,message:'Perintah tidak dikenal.'});
    }
    if(result?.success===false)return res.status(503).json(result);
    return res.json(result);
  } catch(e){console.error('[DEVICE]',e);return res.status(503).json({success:false,message:e.message||'Perangkat lokal tidak tersedia.'});}
});

app.use('/api/tank',requireLocalAuth,tankRoutes);
app.use('/api/access',accessRoutes);
app.use('/api/alerts',alertsRoutes);

const cameraKey=()=>process.env.CAM_KEY||'';
app.post('/api/cam-upload/:id',express.raw({type:'image/jpeg',limit:'2mb'}),(req,res)=>{
  if(!cameraKey()||req.headers['x-cam-key']!==cameraKey())return res.status(401).end();
  const id=String(req.params.id).replace(/[^a-zA-Z0-9_-]/g,'');
  if(!id||!Buffer.isBuffer(req.body)||!req.body.length)return res.status(400).end();
  app.locals.camFrames ||= {}; app.locals.camClients ||= {};
  app.locals.camFrames[id]=req.body;
  for(const client of app.locals.camClients[id]||[]){try{client.write(`--frame\r\nContent-Type: image/jpeg\r\nContent-Length: ${req.body.length}\r\n\r\n`);client.write(req.body);client.write('\r\n');}catch{}}
  res.sendStatus(200);
});
app.get('/cam/:id',requireLocalAuth,(req,res)=>{
  const id=String(req.params.id).replace(/[^a-zA-Z0-9_-]/g,'');
  app.locals.camFrames ||= {}; app.locals.camClients ||= {};
  res.writeHead(200,{'Content-Type':'multipart/x-mixed-replace; boundary=frame','Cache-Control':'no-cache, no-store','Connection':'keep-alive'});
  const clients=app.locals.camClients[id] ||= new Set(); clients.add(res);
  const frame=app.locals.camFrames[id]; if(frame){res.write(`--frame\r\nContent-Type: image/jpeg\r\nContent-Length: ${frame.length}\r\n\r\n`);res.write(frame);res.write('\r\n');}
  req.on('close',()=>clients.delete(res));
});

app.get('/api/status',requireLocalAuth,(_req,res)=>res.json({success:true,...getHomeStatus()}));
const PORT=Number(process.env.PORT||3000);
app.listen(PORT,'0.0.0.0',()=>{startTankMonitor();console.log(`Smart Home lokal berjalan pada port ${PORT}`);console.log(`Dashboard: http://127.0.0.1:${PORT}`);console.log(`Tailscale: http://100.67.121.63:${PORT} (jika tailnet mengizinkan)`);});
