// =====================================================================
//  Scénario d'attaques MQTT ÉTIQUETÉ, pour le jeu de données IDS (banc d'essai isolé, nos propres cartes).
//  Pilote tools/mqtt_attaquant.js (http://localhost:8088) et publie l'étiquette sur « ids/label »
//  au moment exact où chaque attaque commence et s'arrête.
//  Usage : node scenario_mqtt.js        (le robot doit être en navigation, l'enregistreur collecte_ids.js lancé)
// =====================================================================
const http = require("http");
const mqtt = require("C:/Users/yesmi/Downloads/projettttt/dashboard/node_modules/mqtt");

// « node scenario_mqtt.js fin » : seulement l'injection de commande et le flood (pour compléter une session interrompue)
const ETAPES_FIN = [
  ["normal", "/attack?type=off", 20],
  ["mqtt_injection_stop", "/cmd?action=stop", 3],
  ["mqtt_injection_stop", "/cmd?action=stop", 3],
  ["mqtt_injection_stop", "/cmd?action=stop", 3],
  ["normal", "/attack?type=off", 25],
  ["mqtt_flood", "/attack?type=flood", 10],
  ["normal", "/attack?type=off", 20],
];
const ETAPES_COMPLET = [
  // [étiquette, requête vers l'attaquant (ou null), durée en s]
  ["normal", "/attack?type=off", 30],
  ["mqtt_fausse_position", "/attack?type=deplacement", 30],
  ["normal", "/attack?type=off", 20],
  ["mqtt_obstacles_caches", "/attack?type=obstacles", 30],
  ["normal", "/attack?type=off", 20],
  ["mqtt_injection_stop", "/cmd?action=stop", 3],          // commande « stop » injectée (répétée ci-dessous)
  ["mqtt_injection_stop", "/cmd?action=stop", 3],
  ["mqtt_injection_stop", "/cmd?action=stop", 3],
  ["normal", "/attack?type=off", 20],
  ["mqtt_flood", "/attack?type=flood", 10],                // en dernier : peut surcharger Node-RED
  ["normal", "/attack?type=off", 20],
];
const ETAPES = process.argv[2] === "fin" ? ETAPES_FIN : ETAPES_COMPLET;

const c = mqtt.connect("mqtt://127.0.0.1:1883", { clientId: "ids-scenario-" + Date.now() });
const get = (p) => new Promise((ok) => http.get("http://localhost:8088" + p, (r) => { r.resume(); r.on("end", ok); }).on("error", (e) => { console.log("  attaquant injoignable :", e.message); ok(); }));
const label = (l) => new Promise((ok) => c.publish("ids/label", l, ok));
const pause = (s) => new Promise((ok) => setTimeout(ok, s * 1000));

c.on("connect", async () => {
  const t0 = Date.now();
  for (const [l, req, d] of ETAPES) {
    await label(l);
    if (req) await get(req);
    console.log(`${((Date.now() - t0) / 1000).toFixed(0).padStart(4)} s  ${l.padEnd(24)} ${req || ""} (${d} s)`);
    await pause(d);
  }
  await get("/attack?type=off");
  await label("normal");
  console.log("Scénario terminé.");
  c.end(); process.exit(0);
});
