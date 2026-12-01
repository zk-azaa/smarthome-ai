import mqtt from 'mqtt';
import { DatabaseSync } from 'node:sqlite';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const dataDir = path.resolve(here, '../data');
fs.mkdirSync(dataDir, { recursive: true });
const db = new DatabaseSync(path.join(dataDir, 'smarthome.sqlite'));
db.exec(`CREATE TABLE IF NOT EXISTS state (key TEXT PRIMARY KEY, value TEXT NOT NULL, updated_at TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS events (id INTEGER PRIMARY KEY AUTOINCREMENT, topic TEXT NOT NULL, payload TEXT NOT NULL, created_at TEXT NOT NULL);`);
const upsert = db.prepare('INSERT INTO state(key,value,updated_at) VALUES(?,?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value, updated_at=excluded.updated_at');
const insertEvent = db.prepare('INSERT INTO events(topic,payload,created_at) VALUES(?,?,?)');

const state = {
  espOnline: false, megaOnline: false,
  tank: { online: false, level: null, pump: null, auto: null, low: 20, high: 90 },
  lamps: [false, false, false, false],
  servos: { x: 90, y: 90 },
  doors: [false, false, false, false],
  rfidBlocked: true, rfidEvent: null,
  safety: { gas: null, flame: null, alarm: 0, mute: false },
  lastSeen: null
};

for (const row of db.prepare('SELECT key,value FROM state').all()) {
  try {
    if (row.key === 'tank') state.tank = JSON.parse(row.value);
    else if (row.key === 'lamps') state.lamps = JSON.parse(row.value);
    else if (row.key === 'servos') state.servos = JSON.parse(row.value);
    else if (row.key === 'doors') state.doors = JSON.parse(row.value);
    else if (row.key === 'safety') state.safety = JSON.parse(row.value);
    else if (row.key in state) state[row.key] = JSON.parse(row.value);
  } catch {}
}

function save(key, value) {
  upsert.run(key, JSON.stringify(value), new Date().toISOString());
}
function publish(topic, value, retain = false) {
  if (!client.connected) throw new Error('Broker MQTT belum terhubung.');
  client.publish(topic, String(value), { qos: 1, retain });
}

const host = process.env.MQTT_URL || 'mqtt://127.0.0.1:1883';
const client = mqtt.connect(host, {
  username: process.env.MQTT_USERNAME || undefined,
  password: process.env.MQTT_PASSWORD || undefined,
  clientId: `stb-server-${process.pid}`,
  clean: true,
  connectTimeout: 8000,
  reconnectPeriod: 3000
});

client.on('connect', () => {
  console.log(`[MQTT] Terhubung ke ${host}`);
  client.subscribe([
    'device/esp32/status', 'home/status/mega', 'tank/status',
    'home/status/lamp/+', 'home/status/servo/+',
    'access/status/door/+', 'access/status/rfid-blocked', 'access/event',
    'security/status/+', 'device/esp32/heartbeat'
  ], { qos: 1 });
});
client.on('reconnect', () => console.log('[MQTT] Mencoba menghubungkan ulang...'));
client.on('error', err => console.error('[MQTT]', err.message));
client.on('message', (topicBuf, payloadBuf) => {
  const topic = topicBuf.toString();
  const raw = payloadBuf.toString();
  let value = raw;
  try { value = JSON.parse(raw); } catch {}
  const parts = topic.split('/');
  const now = new Date().toISOString();
  state.lastSeen = now;
  if (topic === 'device/esp32/status') state.espOnline = raw === 'online';
  else if (topic === 'home/status/mega') state.megaOnline = raw === 'online';
  else if (topic === 'tank/status' && value && typeof value === 'object') {
    state.tank = { ...state.tank, ...value, online: state.espOnline && state.megaOnline, updatedAt: now };
    save('tank', state.tank);
  } else if (parts[0] === 'home' && parts[2] === 'lamp' && parts.length === 4) {
    const i = Number(parts[3]); if (i >= 0 && i < 4) state.lamps[i] = raw === '1'; save('lamps', state.lamps);
  } else if (parts[0] === 'home' && parts[2] === 'servo' && parts.length === 4) {
    const axis = parts[3]; if (axis === 'x' || axis === 'y') state.servos[axis] = Number(raw); save('servos', state.servos);
  } else if (parts[0] === 'access' && parts[1] === 'status' && parts[2] === 'door') {
    const i = Number(parts[3]); if (i >= 0 && i < 4) state.doors[i] = raw === '1'; save('doors', state.doors);
  } else if (topic === 'access/status/rfid-blocked') state.rfidBlocked = raw === '1';
  else if (topic === 'access/event') { state.rfidEvent = raw; insertEvent.run(topic, raw, now); }
  else if (parts[0] === 'security' && parts[1] === 'status') {
    if (parts[2] === 'gas') state.safety.gas = Number(raw);
    if (parts[2] === 'flame') state.safety.flame = Number(raw);
    if (parts[2] === 'alarm') state.safety.alarm = Number(raw);
    if (parts[2] === 'mute') state.safety.mute = raw === '1';
    save('safety', state.safety);
  }
  save('espOnline', state.espOnline); save('megaOnline', state.megaOnline);
});

export function getState() {
  const snapshot = structuredClone(state);
  snapshot.espOnline = Boolean(client.connected && state.espOnline);
  snapshot.megaOnline = Boolean(client.connected && state.megaOnline);
  const online = snapshot.espOnline && snapshot.megaOnline;
  return { ...snapshot, tank: { ...snapshot.tank, online } };
}
export function isMqttConnected() { return client.connected; }
export function sendCommand(topic, value) { publish(topic, value); return { success: true, topic, command: String(value) }; }
export function publishStatus(topic, value) { publish(topic, value, true); }
export function getRecentEvents(limit = 30) {
  return db.prepare('SELECT topic,payload,created_at FROM events ORDER BY id DESC LIMIT ?').all(limit);
}
