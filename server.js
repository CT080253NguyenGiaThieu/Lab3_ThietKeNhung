const express = require("express");
const mqtt = require("mqtt");
const bcrypt = require("bcryptjs");
const jwt = require("jsonwebtoken");
const fs = require("fs");
const path = require("path");

const app = express();
const PORT = 3000;
const JWT_SECRET = "hvktmm_lab3_secret_key_2026";
const DB_FILE = path.join(__dirname, "data.json");

const FARM_BASE = "tkhtnhung/thieu/lab3_smartfarm";
const LED_BASE = "tkhtnhung/thieu/lab3_ledads";

app.use(express.json());
app.use(express.static(path.join(__dirname, "public")));

// ==================== DATABASE (JSON PERSISTENCE) ====================
function loadDB() {
  if (fs.existsSync(DB_FILE))
    return JSON.parse(fs.readFileSync(DB_FILE, "utf8"));
  const initial = {
    users: [
      {
        username: "admin",
        passHash: bcrypt.hashSync("admin123", 10),
        role: "admin",
        boards: ["LED_01", "LED_02"],
      },
      {
        username: "user1",
        passHash: bcrypt.hashSync("123456", 10),
        role: "user",
        boards: ["LED_01"],
      },
      {
        username: "user2",
        passHash: bcrypt.hashSync("123456", 10),
        role: "user",
        boards: ["LED_02"],
      },
    ],
    farmHistory: [],
  };
  fs.writeFileSync(DB_FILE, JSON.stringify(initial, null, 2));
  return initial;
}
function saveDB() {
  fs.writeFileSync(DB_FILE, JSON.stringify(db, null, 2));
}

const db = loadDB();

// Trạng thái realtime trong RAM
let farmLatest = null;
let farmAlerts = [];
let ledStates = {
  LED_01: {
    power: true,
    brightness: 5,
    speed: 60,
    effect: "SCROLL",
    text: "CHUA DONG BO",
  },
  LED_02: {
    power: true,
    brightness: 5,
    speed: 60,
    effect: "SCROLL",
    text: "CHUA DONG BO",
  },
};
let lastHistorySave = 0;
let ledPendingUntil = {};
let farmPending = null;

// ==================== KẾT NỐI MQTT BROKER ====================
const mqttClient = mqtt.connect("mqtt://broker.hivemq.com:1883");

mqttClient.on("connect", () => {
  console.log("[MQTT] Đã kết nối broker.hivemq.com");
  mqttClient.subscribe([
    `${FARM_BASE}/status`,
    `${FARM_BASE}/alert`,
    `${LED_BASE}/status`,
  ]);
});

mqttClient.on("message", (topic, payload) => {
  let data;
  try {
    data = JSON.parse(payload.toString());
  } catch {
    return;
  }

  if (topic === `${FARM_BASE}/status`) {
    let merged = { ...data, updatedAt: new Date().toLocaleTimeString("vi-VN") };
    if (farmPending && Date.now() < farmPending.until && farmLatest) {
      const b = farmPending.body || {};
      let synced = false;
      if (typeof b.dev === "string") {
        const expected = b.dev === "pump" && b.state && Number(data.water) < 10 ? false : !!b.state;
        synced = data.autoMode === false && !!(data.dev && data.dev[b.dev]) === expected;
        if (!synced) {
          merged.autoMode = false;
          merged.dev = { ...(data.dev || {}), [b.dev]: expected };
        }
      } else if (typeof b.autoMode === "boolean") {
        synced = data.autoMode === b.autoMode;
        if (!synced) merged.autoMode = b.autoMode;
      } else if (b.cfg && typeof b.cfg === "object") {
        const sOk = b.cfg.soilMin === undefined || Number(data.soilMin) === Number(b.cfg.soilMin);
        const tOk = b.cfg.tempMax === undefined || Number(data.tempMax) === Number(b.cfg.tempMax);
        synced = sOk && tOk;
        if (!synced) {
          if (b.cfg.soilMin !== undefined) merged.soilMin = Number(b.cfg.soilMin);
          if (b.cfg.tempMax !== undefined) merged.tempMax = Number(b.cfg.tempMax);
        }
      }
      if (synced) farmPending = null;
    } else if (farmPending && Date.now() >= farmPending.until) {
      farmPending = null;
    }
    farmLatest = merged;
    // Lưu lịch sử mỗi 10 giây (tối đa 100 điểm dữ liệu gần nhất)
    if (Date.now() - lastHistorySave >= 10000) {
      lastHistorySave = Date.now();
      db.farmHistory.push({
        time: new Date().toLocaleTimeString("vi-VN"),
        temp: Number(data.temp || 0),
        hum: Number(data.hum || 0),
        soil: Number(data.soil || 0),
        water: Number(data.water || 0),
      });
      if (db.farmHistory.length > 100) db.farmHistory.shift();
      saveDB();
    }
  } else if (topic === `${FARM_BASE}/alert`) {
    farmAlerts.unshift({
      ...data,
      time: new Date().toLocaleTimeString("vi-VN"),
    });
    farmAlerts = farmAlerts.slice(0, 20);
  } else if (topic === `${LED_BASE}/status`) {
    const now = Date.now();
    for (const [id, state] of Object.entries(data)) {
      if (ledPendingUntil[id] && now < ledPendingUntil[id]) {
        const cur = ledStates[id] || {};
        const synced =
          state.power === cur.power &&
          state.text === cur.text &&
          state.effect === cur.effect &&
          Number(state.brightness) === Number(cur.brightness) &&
          Number(state.speed) === Number(cur.speed);
        if (!synced) continue;
        delete ledPendingUntil[id];
      }
      ledStates[id] = state;
    }
  }
});

// ==================== MIDDLEWARE XÁC THỰC (JWT) ====================
function authRequired(req, res, next) {
  const token = (req.headers.authorization || "").replace("Bearer ", "");
  if (!token) return res.status(401).json({ error: "Chưa đăng nhập" });
  try {
    const decoded = jwt.verify(token, JWT_SECRET);
    const user = db.users.find((u) => u.username === decoded.username);
    if (!user)
      return res.status(401).json({ error: "Tài khoản không tồn tại" });
    req.user = user;
    next();
  } catch {
    res.status(401).json({ error: "Token không hợp lệ hoặc đã hết hạn" });
  }
}

function adminOnly(req, res, next) {
  if (req.user.role !== "admin")
    return res.status(403).json({ error: "Chỉ Admin mới có quyền này" });
  next();
}

// ==================== API ĐĂNG NHẬP & NGƯỜI DÙNG (BÀI 3.2) ====================
app.post("/api/auth/login", (req, res) => {
  const { username, password } = req.body || {};
  const user = db.users.find((u) => u.username === username);
  if (!user || !bcrypt.compareSync(password || "", user.passHash)) {
    return res.status(401).json({ error: "Sai tên đăng nhập hoặc mật khẩu" });
  }
  const token = jwt.sign(
    { username: user.username, role: user.role },
    JWT_SECRET,
    { expiresIn: "12h" },
  );
  res.json({
    token,
    user: { username: user.username, role: user.role, boards: user.boards },
  });
});

app.get("/api/users", authRequired, adminOnly, (req, res) => {
  res.json(
    db.users.map((u) => ({
      username: u.username,
      role: u.role,
      boards: u.boards,
    })),
  );
});

app.post("/api/users", authRequired, adminOnly, (req, res) => {
  const { username, password, boards } = req.body || {};
  if (!username || !password)
    return res.status(400).json({ error: "Thiếu username hoặc mật khẩu" });
  if (db.users.some((u) => u.username === username))
    return res.status(409).json({ error: "Username đã tồn tại" });
  db.users.push({
    username: username.trim(),
    passHash: bcrypt.hashSync(password, 10),
    role: "user",
    boards: Array.isArray(boards) ? boards : [],
  });
  saveDB();
  res.json({ ok: true });
});

app.delete("/api/users/:username", authRequired, adminOnly, (req, res) => {
  const target = req.params.username;
  if (target === "admin")
    return res.status(400).json({ error: "Không thể xóa admin" });
  db.users = db.users.filter((u) => u.username !== target);
  saveDB();
  res.json({ ok: true });
});

// ==================== API ĐIỀU KHIỂN ĐÈN LED (BÀI 3.2) ====================
app.get("/api/led/boards", authRequired, (req, res) => {
  const allowed = {};
  for (const id of req.user.boards) {
    if (ledStates[id]) allowed[id] = ledStates[id];
  }
  res.json({ mqttConnected: mqttClient.connected, boards: allowed });
});

app.post("/api/led/cmd", authRequired, (req, res) => {
  const { boardId, text, effect, brightness, speed, power } = req.body || {};
  if (!req.user.boards.includes(boardId)) {
    return res
      .status(403)
      .json({ error: `Bạn không có quyền điều khiển biển ${boardId}` });
  }
  const cmd = { boardId };
  if (typeof power === "boolean") cmd.power = power;
  if (typeof text === "string") cmd.text = text;
  if (typeof effect === "string") cmd.effect = effect;
  if (Number.isFinite(Number(brightness))) cmd.brightness = Number(brightness);
  if (Number.isFinite(Number(speed))) cmd.speed = Number(speed);

  if (ledStates[boardId]) {
    const { boardId: _id, ...patch } = cmd;
    ledStates[boardId] = { ...ledStates[boardId], ...patch };
    ledPendingUntil[boardId] = Date.now() + 3000;
  }

  mqttClient.publish(`${LED_BASE}/cmd`, JSON.stringify(cmd));
  res.json({ ok: true, sent: cmd });
});

// ==================== API NÔNG TRẠI THÔNG MINH (BÀI 3.1) ====================
app.get("/api/farm/status", (req, res) => {
  res.json({
    mqttConnected: mqttClient.connected,
    latest: farmLatest,
    alerts: farmAlerts,
  });
});

app.get("/api/farm/history", (req, res) => {
  res.json(db.farmHistory);
});

app.post("/api/farm/cmd", (req, res) => {
  const body = req.body || {};
  if (farmLatest) {
    if (typeof body.dev === "string") {
      const allowOn = !(body.dev === "pump" && body.state && Number(farmLatest.water) < 10);
      farmLatest.autoMode = false;
      farmLatest.dev = { ...(farmLatest.dev || {}), [body.dev]: allowOn ? !!body.state : false };
    } else if (typeof body.autoMode === "boolean") {
      farmLatest.autoMode = body.autoMode;
    } else if (body.cfg && typeof body.cfg === "object") {
      if (Number.isFinite(Number(body.cfg.soilMin))) farmLatest.soilMin = Number(body.cfg.soilMin);
      if (Number.isFinite(Number(body.cfg.tempMax))) farmLatest.tempMax = Number(body.cfg.tempMax);
    }
    farmPending = { until: Date.now() + 3000, body };
  }
  mqttClient.publish(`${FARM_BASE}/cmd`, JSON.stringify(body));
  res.json({ ok: true });
});

// ==================== KHỞI CHẠY SERVER ====================
app.listen(PORT, "0.0.0.0", () => {
  console.log(`Server đang chạy tại:`);
  console.log(`  - Bài 3.1 (Smart Farm): http://localhost:${PORT}/farm.html`);
  console.log(`  - Bài 3.2 (LED Ads):    http://localhost:${PORT}/led.html`);
});
