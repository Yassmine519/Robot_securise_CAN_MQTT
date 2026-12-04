// Ajoute la carte « IDS — détection d'attaques » au dashboard Node-RED (robot/r1/ids -> bandeau vert/rouge + journal).
// Passe par l'API d'administration de Node-RED (déploiement à chaud), après une sauvegarde de flows.json.
//   node outils/ajouter_carte_ids.js
const fs = require("fs");
const URL = "http://127.0.0.1:1880/flows";
const SAUVE = "C:/Users/yesmi/Downloads/projettttt/dashboard/flows.avant_ids_" + Date.now() + ".json";

const TPL = `<template>
  <div class="ids" :class="cls">
    <div class="pt"></div>
    <div class="txt">
      <div class="v">{{ titre }}</div>
      <div class="s">{{ sous }}</div>
    </div>
    <div class="sc" v-if="cur && cur.score !== undefined">
      <div class="l">score IA</div>
      <div class="n" :class="{ haut: cur.ia }">{{ cur.score.toFixed(3) }}</div>
      <div class="l">seuil {{ cur.seuil.toFixed(3) }}</div>
    </div>
  </div>
  <div class="regles" v-if="cur && cur.alerte && cur.regles && cur.regles.length">
    Règles déclenchées : <b v-for="r in cur.regles" :key="r">{{ noms[r] || r }}</b>
  </div>
  <div class="jt">Journal des alertes IDS</div>
  <div v-if="!journal.length" class="vide">aucune alerte</div>
  <div v-for="(a, i) in journal" :key="i" class="ja"><span>{{ a.h }}</span> {{ a.type }}</div>
</template>

<script>
export default {
  data () { return { noms: { debit: "débit > 12 msg/s", malforme: "message mal formé", sequence: "séquence qui recule",
                              horloge: "horloge incohérente", gyrophare: "gyrophare usurpé", stop: "rafale de stop" } } },
  computed: {
    p () { return (this.msg && this.msg.payload) || {} },
    cur () { return this.p.cur },
    journal () { return this.p.journal || [] },
    cls () { return !this.cur || this.cur.etat ? "attente" : this.cur.alerte ? "attaque" : "normal" },
    titre () { return this.cls === "attaque" ? "⚠ ATTAQUE DÉTECTÉE" : this.cls === "normal" ? "✓ Aucune attaque" : "IDS en attente" },
    sous () {
      if (this.cls === "attaque") return this.cur.type + "  ·  détectée par " + ((this.cur.regles || []).length ? "règles" : "") + ((this.cur.regles || []).length && this.cur.ia ? " + " : "") + (this.cur.ia ? "IA (Isolation Forest)" : "")
      if (this.cls === "normal") return "Règles + Isolation Forest, analyse de chaque seconde de télémétrie"
      return "lancer ids/ids_temps_reel.py sur le PC"
    }
  }
}
</script>

<style scoped>
.ids { display: flex; align-items: center; gap: 18px; padding: 14px 18px; border-radius: 12px; border: 2px solid #CBD5E1; background: #F8FAFC; }
.ids .pt { width: 20px; height: 20px; border-radius: 50%; background: #94A3B8; flex: none; }
.ids .txt { flex: 1; }
.ids .v { font-size: 24px; font-weight: 800; letter-spacing: .5px; }
.ids .s { font-size: 14px; color: #475569; margin-top: 2px; }
.normal { border-color: #16A34A; background: #F0FDF4; } .normal .pt { background: #16A34A; } .normal .v { color: #15803D; }
.attaque { border-color: #DC2626; background: #FEF2F2; animation: clig 1s infinite; } .attaque .pt { background: #DC2626; box-shadow: 0 0 12px #DC2626; } .attaque .v { color: #B91C1C; }
@keyframes clig { 50% { background: #FECACA; } }
.sc { text-align: center; min-width: 110px; } .sc .l { font-size: 11px; color: #64748B; } .sc .n { font-size: 22px; font-weight: 800; color: #0F172A; } .sc .haut { color: #DC2626; }
.regles { margin: 8px 2px 0; font-size: 13px; color: #7F1D1D; } .regles b { background: #FEE2E2; border-radius: 6px; padding: 1px 7px; margin-left: 6px; }
.jt { font-weight: 700; margin: 12px 0 4px; font-size: 13px; }
.vide { color: #6B7280; font-size: 13px; }
.ja { font-size: 13px; padding: 3px 0; border-bottom: 1px solid #F1F5F9; color: #B91C1C; } .ja span { font-family: monospace; color: #475569; margin-right: 8px; }
</style>`;

const FN = `// Garde le dernier verdict + un journal des alertes (une ligne par début d'alerte)
const j = context.get("journal") || [];
const avant = context.get("avant") || false;
const p = msg.payload || {};
if (p.alerte && !avant) {
  j.unshift({ h: new Date().toLocaleTimeString("fr-FR"), type: p.type || "attaque" });
  j.splice(8);
}
context.set("journal", j);
context.set("avant", !!p.alerte);
msg.payload = { cur: p, journal: j };
return msg;`;

(async () => {
  const r = await fetch(URL, { headers: { "Node-RED-API-Version": "v1" } });
  const flows = await r.json();
  fs.writeFileSync(SAUVE, JSON.stringify(flows, null, 2));
  if (flows.some(n => n.id === "grp_ids")) { console.log("Carte IDS déjà présente : rien à faire."); return; }
  const page = flows.find(n => n.type === "ui-group" && n.id === "grp_etat").page;
  for (const n of flows) if (n.type === "ui-group" && n.page === page && +n.order >= 3) n.order = +n.order + 1;
  flows.push(
    { id: "grp_ids", type: "ui-group", name: "IDS — détection d'attaques (IA)", page, width: "12", height: "1", order: 3,
      showTitle: true, className: "", visible: "true", disabled: "false", groupType: "default" },
    { id: "in_ids", type: "mqtt in", z: "tab_robot", name: "robot/r1/ids", topic: "robot/r1/ids", qos: "0", datatype: "json",
      broker: "mqtt_local", nl: false, rap: true, rh: 0, inputs: 0, x: 140, y: 1100, wires: [["fn_ids"]] },
    { id: "fn_ids", type: "function", z: "tab_robot", name: "verdict IDS + journal", func: FN, outputs: 1, timeout: 0,
      noerr: 0, initialize: "", finalize: "", libs: [], x: 360, y: 1100, wires: [["tpl_ids"]] },
    { id: "tpl_ids", type: "ui-template", z: "tab_robot", group: "grp_ids", page: "", ui: "", name: "Carte IDS", order: 1,
      width: 12, height: 0, head: "", format: TPL, storeOutMessages: true, passthru: false, resendOnRefresh: true,
      templateScope: "local", className: "", x: 580, y: 1100, wires: [[]] },
  );
  const d = await fetch(URL, { method: "POST", body: JSON.stringify(flows),
    headers: { "Content-Type": "application/json", "Node-RED-Deployment-Type": "full", "Node-RED-API-Version": "v1" } });
  console.log("Déploiement :", d.status, await d.text(), "| sauvegarde :", SAUVE);
})();
