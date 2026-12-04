// =====================================================================
//  Simulateur de télémétrie pour les CAPTURES D'ÉCRAN du dashboard (présentation).
//  Publie, au même format que robot_mqtt/src/main.cpp, un robot virtuel qui fait le parcours
//  « rectangle 50 x 30 cm » : position, cap, encodeurs, tr/min, MPU6050, ultrasons, état CAN, gyrophare.
//  Ne publie AUCUNE commande (rien sur robot/r1/cmd) : le vrai robot ne peut pas bouger.
//  Usage : node simulateur_dashboard.js [duree_s=120]
// =====================================================================
const mqtt = require("C:/Users/yesmi/Downloads/projettttt/dashboard/node_modules/mqtt");

const DUREE = (+process.argv[2] || 120) * 1000;
const T = "robot/r1/";
const c = mqtt.connect("mqtt://127.0.0.1:1883", { clientId: "simulateur-" + Date.now() });

const CPR = 700, ROUE_CM = 20.4, V = 10, W = 60;        // impulsions/tour, circonférence, cm/s, °/s
const PLAN = [["A", 50], ["T", 90], ["A", 30], ["T", 90], ["A", 50], ["T", 90], ["A", 30], ["T", 90]];
const bruit = (a) => (Math.random() * 2 - 1) * a;

let seq = 0, t0 = Date.now(), x = 0, y = 0, th = 0, dist = 0, encL = 0, encR = 0;
let etape = 0, reste = PLAN[0][1], tour = 0;

function publierChemin() {
  const pts = [[x, y]]; let px = x, py = y, pc = th;
  for (const [k, v] of PLAN) { if (k === "T") { pc += v; continue; } px += v * Math.cos(pc * Math.PI / 180); py += v * Math.sin(pc * Math.PI / 180); pts.push([+px.toFixed(1), +py.toFixed(1)]); }
  c.publish(T + "path", JSON.stringify({ name: "rect", pts }), { qos: 1 });
}

function pas(dt) {                                       // dt en s
  const [k] = PLAN[etape];
  let vl = 0, vr = 0, gz = 0;
  if (k === "A") {
    const d = Math.min(V * dt, reste); reste -= d;
    const derive = bruit(0.4);                             // petite dérive réaliste
    th += derive * dt;
    x += d * Math.cos(th * Math.PI / 180); y += d * Math.sin(th * Math.PI / 180); dist += d;
    vl = vr = d / dt; gz = derive;
  } else {
    const a = Math.min(W * dt, reste); reste -= a; th += a;
    const arc = (a * Math.PI / 180) * 6.5;                 // demi-voie 6,5 cm
    vl = -arc / dt; vr = arc / dt; gz = a / dt;
  }
  encL += Math.round((vl * dt / ROUE_CM) * CPR); encR += Math.round((vr * dt / ROUE_CM) * CPR);
  if (reste <= 0.001) {
    etape = (etape + 1) % PLAN.length; reste = PLAN[etape][1];
    if (etape === 0) { tour++; if (process.env.SIM_EVENTS) c.publish(T + "event", `parcours rect : tour ${tour} termine`); }
  }
  return { vl, vr, gz };
}

function ultra() {                                       // murs d'une petite arène 120 x 90 cm
  const r = th * Math.PI / 180;
  const devant = Math.cos(r) > 0.7 ? 120 - x : Math.cos(r) < -0.7 ? x + 20 : Math.sin(r) > 0.7 ? 90 - y : y + 20;
  const f = (v) => Math.max(8, Math.min(255, Math.round(v + bruit(2))));
  return [f(devant + 20), 255, 255, f(40 + bruit(3)), f(55 + bruit(3))];
}

c.on("connect", () => {
  console.log("Simulateur connecté : robot virtuel en parcours rectangle (aucune commande publiée).");
  c.publish(T + "status", "online");
  publierChemin();
  const id = setInterval(() => {
    const { vl, vr, gz } = pas(0.2);
    const k = PLAN[etape][0];
    const m = {
      seq: ++seq, t: Date.now() - t0, mode: "path", imu_ok: true,
      ax: +(bruit(0.03)).toFixed(3), ay: +(bruit(0.03)).toFixed(3), az: +(0.99 + bruit(0.01)).toFixed(3),
      gx: +bruit(0.6).toFixed(2), gy: +bruit(0.6).toFixed(2), gz: +(gz + bruit(0.8)).toFixed(2), temp: +(23.4 + bruit(0.2)).toFixed(1),
      line: [0, 0, 0], pos: 0, lost: true,
      ml: k === "A" ? 35 : -30, mr: k === "A" ? 35 : 30, enc_l: encL, enc_r: encR,
      rpm_l: +(vl / ROUE_CM * 60 + bruit(0.8)).toFixed(1), rpm_r: +(vr / ROUE_CM * 60 + bruit(0.8)).toFixed(1),
      bat: +(7.86 - seq * 0.0002).toFixed(2), bat_mv: Math.round((7.86 - seq * 0.0002) * 1000), rssi: -56 + Math.round(bruit(3)),
      x: +x.toFixed(1), y: +y.toFixed(1), th: +(((th % 360) + 360) % 360).toFixed(1), th_enc: +(((th + 1.5) % 360)).toFixed(1), dist: +dist.toFixed(1),
      path: "rect", step: etape + 1, nsteps: PLAN.length,
      step_txt: k === "A" ? `avance ${PLAN[etape][1]} cm` : `tourne ${PLAN[etape][1]} deg`, cpr: CPR,
      imu_err: 0, cmd_ok: 12, cmd_rej: 0,
      can: "ok", can_line: true, esp2: true, gyro_cmd: "vert", gyro: "vert", esp2_secu: false,
      can_tx_err: 0, can_rx_err: 0, can_rej: 0, esp2_rej: 0, can_tx_fail: 0,
      ultra_ok: true, ultra: ultra(),
    };
    c.publish(T + "telemetry", JSON.stringify(m));
    if (seq % 25 === 0) c.publish(T + "status", "online");
  }, 200);
  setTimeout(() => { clearInterval(id); c.publish(T + "status", "offline", () => { console.log("Fin du simulateur."); c.end(); process.exit(0); }); }, DUREE);
});
