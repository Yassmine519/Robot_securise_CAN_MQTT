// =====================================================================
//  Enregistreur du jeu de données de l'IDS (PFE sécurité embarquée, 02/12/2026)
//
//  Usage : node collecte_ids.js <nom_session> [duree_max_minutes]
//  Écrit dans nouveauROBOT/ids/donnees/ :
//    <date>_<nom_session>_telemetrie.jsonl   1 ligne par message de télémétrie (5/s), + champs ajoutés :
//        tr (heure PC, ms), dt (ms depuis la télémétrie précédente), label, session
//    <date>_<nom_session>_evenements.jsonl   événements du robot, statut, commandes envoyées, changements d'étiquette
//
//  ÉTIQUETTE : publiée sur le topic MQTT « ids/label » (ex. normal, mqtt_fausse_position, can_spoof_rouge…),
//  avec outils/label.js. Elle reste active jusqu'au changement suivant. Au départ : « normal ».
// =====================================================================
const fs = require("fs");
const path = require("path");
const mqtt = require("C:/Users/yesmi/Downloads/projettttt/dashboard/node_modules/mqtt");

const session = process.argv[2] || "session";
const dureeMax = parseFloat(process.argv[3] || "60") * 60000;
const dossier = path.join(__dirname, "..", "ids", "donnees");
fs.mkdirSync(dossier, { recursive: true });
const jour = new Date().toISOString().slice(0, 10);
const fTel = path.join(dossier, `${jour}_${session}_telemetrie.jsonl`);
const fEvt = path.join(dossier, `${jour}_${session}_evenements.jsonl`);

let label = "normal";
let nTel = 0, nLabel = 0, dernierTr = 0, dernierSeq = null, sautsSeq = 0, maxDt = 0;
const t0 = Date.now();

const c = mqtt.connect("mqtt://127.0.0.1:1883", { clientId: "ids-collecte-" + Date.now() });
c.on("connect", () => {
  c.subscribe(["robot/r1/telemetry", "robot/r1/event", "robot/r1/status", "robot/r1/cmd", "ids/label"]);
  ecrireEvt({ type: "debut", session, label });
  console.log(`Enregistrement « ${session} » -> ${fTel}`);
});

function ecrireEvt(o) {
  fs.appendFileSync(fEvt, JSON.stringify({ tr: Date.now(), label, session, ...o }) + "\n");
}

c.on("message", (topic, p) => {
  const s = p.toString();
  if (topic === "ids/label") {
    const ancien = label;
    label = s.trim() || "normal";
    ecrireEvt({ type: "label", ancien, nouveau: label });
    console.log(`${((Date.now() - t0) / 1000).toFixed(0).padStart(5)} s  ETIQUETTE : ${ancien} -> ${label}`);
    return;
  }
  if (topic === "robot/r1/telemetry") {
    let j;
    try { j = JSON.parse(s); } catch (e) { ecrireEvt({ type: "telemetrie_illisible", brut: s.slice(0, 200) }); return; }
    const tr = Date.now();
    const dt = dernierTr ? tr - dernierTr : 0;
    if (dt > maxDt) maxDt = dt;
    dernierTr = tr;
    if (dernierSeq !== null && typeof j.seq === "number" && j.seq !== dernierSeq + 1) sautsSeq++;
    if (typeof j.seq === "number") dernierSeq = j.seq;
    fs.appendFileSync(fTel, JSON.stringify({ tr, dt, label, session, ...j }) + "\n");
    nTel++; nLabel++;
    return;
  }
  ecrireEvt({ type: topic.split("/").pop(), message: s });
});

setInterval(() => {
  const ts = ((Date.now() - t0) / 1000).toFixed(0).padStart(5);
  console.log(`${ts} s  telemetrie : ${nTel} lignes (+${nLabel} en 10 s) | etiquette : ${label} | sauts de seq : ${sautsSeq} | plus long silence : ${maxDt} ms`);
  nLabel = 0; maxDt = 0;
}, 10000);

function fin() { ecrireEvt({ type: "fin", lignes: nTel }); console.log(`Fin : ${nTel} lignes enregistrées.`); process.exit(0); }
setTimeout(fin, dureeMax);
process.on("SIGINT", fin);
process.on("SIGTERM", fin);
