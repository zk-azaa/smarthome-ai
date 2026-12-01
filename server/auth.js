import crypto from 'node:crypto';
const password = () => process.env.LOCAL_ADMIN_PASSWORD || '';
const secret = () => process.env.LOCAL_SESSION_SECRET || 'CHANGE_THIS_LOCAL_SESSION_SECRET';
const tokenFor = () => crypto.createHash('sha256').update(`${password()}:${secret()}`).digest('hex');
export async function getUserFromRequest(req) {
  const token = String(req.headers.authorization || '').replace(/^Bearer\s+/i,'') || String(req.query.token || '');
  if (!token || !password()) return null;
  const expected = tokenFor();
  const a=Buffer.from(token), b=Buffer.from(expected);
  if(a.length!==b.length || !crypto.timingSafeEqual(a,b)) return null;
  return { id:'local-admin', email:'admin-lokal' };
}
export async function requireUser(req,res,next){
  const user=await getUserFromRequest(req);
  if(!user)return res.status(401).json({success:false,message:'Sesi lokal tidak valid. Silakan login ulang.'});
  req.user=user; next();
}
export function createLocalToken(){ return tokenFor(); }
