// Vue « CFM » du bus CAN par MQTT : toutes les 3 s, état CAN, erreurs, rejets, gyrophare, distances.
// Usage : node etat_can.js <secondes>   (utilise le module mqtt du dashboard)
const mqtt = require("C:/Users/yesmi/Downloads/projettttt/dashboard/node_modules/mqtt");
const duree = parseFloat(process.argv[2] || "20") * 1000;
const c = mqtt.connect("mqtt://127.0.0.1:1883", { clientId: "outil-etat-can-" + Date.now() });
const t0 = Date.now();
let last = null, r0 = null, n = 0;
c.on("connect", () => c.subscribe(["robot/r1/telemetry", "robot/r1/event"]));
c.on("message", (t, p) => {
  if (t.endsWith("/event")) { console.log(`${((Date.now() - t0) / 1000).toFixed(1).padStart(5)} s  EVENT : ${p}`); return; }
  try { last = JSON.parse(p); n++; if (r0 === null) r0 = last.can_rej; } catch (e) {}
});
setInterval(() => {
  const ts = ((Date.now() - t0) / 1000).toFixed(0).padStart(3) + " s";
  if (!last) { console.log(`${ts}  (pas de telemetrie)`); return; }
  const l = last;
  console.log(`${ts}  mode=${l.mode} can=${l.can} tx_err=${l.can_tx_err} rx_err=${l.can_rx_err} rej+${l.can_rej - r0} tx_fail=${l.can_tx_fail} cmd=${l.gyro_cmd} affiche=${l.gyro} ultra_ok=${l.ultra_ok} ultra=${l.ultra} bat=${l.bat} msg=${n}`);
  n = 0;
}, 3000);
setTimeout(() => process.exit(0), duree);
