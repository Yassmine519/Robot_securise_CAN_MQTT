"""IDS EN TEMPS RÉEL (PFE sécurité embarquée, 02/12/2026).

  ids\\.venv\\Scripts\\python.exe ids\\ids_temps_reel.py        puis ouvrir http://localhost:8090

Écoute le broker MQTT du PC (robot/r1/telemetry + robot/r1/cmd), et toutes les 0,5 s analyse la dernière seconde :
  1. calcule les 29 mesures (ids/features.py : exactement celles de l'entraînement) ;
  2. niveau 1 : RÈGLES (débit, séquence qui recule, horloge, message mal formé, gyrophare, rafale de stop) ;
  3. niveau 2 : ISOLATION FOREST (ids/modele/isolation_forest.joblib) : score d'anomalie comparé au seuil appris ;
  4. publie le verdict sur robot/r1/ids (JSON) -> carte IDS du dashboard + buzzer du robot (IO16) ;
  5. affiche tout sur une page web locale (port 8090) et dans le terminal.
Ne publie AUCUNE commande au robot : l'IDS observe et alerte seulement.
"""
import json, os, sys, threading, time
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import numpy as np
import pandas as pd
import joblib
import paho.mqtt.client as mqtt

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import features as F

try:
    sys.stdout.reconfigure(encoding="utf-8")
except Exception:
    pass

BROKER, PORT_WEB = "127.0.0.1", 8090
T_TELE, T_CMD, T_IDS = "robot/r1/telemetry", "robot/r1/cmd", "robot/r1/ids"
MAINTIEN_S = 3.0                       # l'alerte reste affichée 3 s après la dernière fenêtre suspecte

M = joblib.load(os.path.join(ICI, "modele", "isolation_forest.joblib"))
MODELE, SEUIL = M["modele"], M["seuil"]
# profil du « normal » appris : sert à EXPLIQUER une alerte de l'IA (mesures les plus éloignées de l'habitude)
_df = pd.read_csv(os.path.join(ICI, "donnees_fenetres.csv"))
_n = _df[_df.classe == "normal"][F.NOMS]
MOY, ECART = _n.mean(), _n.std().replace(0, 1e-6)

LIBELLES = {
    "n_msg": "messages dans la seconde", "debit": "messages/s", "n_malforme": "messages mal formés",
    "dt_moy": "écart moyen entre messages (ms)", "dt_max": "plus long silence (ms)", "dt_std": "régularité (ms)",
    "seq_sauts": "sauts de numéro de séquence", "seq_retours": "numéro de séquence qui recule",
    "t_sauts": "sauts d'horloge du robot", "pos_saut_max": "saut de position (cm)", "cap_saut_max": "saut de cap (°)",
    "rpm_moy": "vitesse des roues (tr/min)", "frac_cmd_sans_mouv": "moteurs commandés sans mouvement",
    "n_changements_mode": "changements de mode", "can_non_ok_frac": "bus CAN en défaut",
    "can_tx_err_max": "erreurs d'émission CAN", "can_rej_delta": "trames CAN rejetées",
    "gyro_ecart_frac": "gyrophare ≠ couleur commandée", "ultra_ko_frac": "ultrasons absents",
    "ultra_av_min": "distance avant mini (cm)", "ultra_tout_libre_frac": "ultrasons « tout libre »",
    "ultra_av_std": "variation distance avant", "az_moy": "accélération verticale (g)", "az_std": "vibrations (g)",
    "gz_std": "variation rotation (°/s)", "bat_ecart": "variation batterie (V)", "rssi_moy": "signal Wi-Fi (dBm)",
    "n_cmd": "commandes reçues", "n_cmd_stop": "commandes « stop »",
}

REGLES = [  # (code, description, test sur le dict des mesures)
    ("debit", "Plus de 12 messages/s (le robot en envoie 5)", lambda d: d["debit"] > 12),
    ("malforme", "Message qui n'a pas le format du robot", lambda d: d["n_malforme"] > 0),
    ("sequence", "Numéro de séquence qui recule : deux sources publient", lambda d: d["seq_retours"] > 0),
    ("horloge", "Horloge du robot incohérente", lambda d: d["t_sauts"] > 0),
    ("gyrophare", "Couleur affichée ≠ couleur commandée (usurpation CAN)", lambda d: d["gyro_ecart_frac"] > 0.5 and d["can_non_ok_frac"] == 0),  # CAN perdu = panne, pas usurpation
    ("stop", "Rafale de commandes « stop »", lambda d: d["n_cmd_stop"] >= 2),
]

verrou = threading.Lock()
tele = deque()                # (tr, dict)
cmds = deque()                # (tr, texte)
dernier_tele = 0.0
etat = {"verdict": "attente", "type": "", "score": 0.0, "seuil": SEUIL, "regles": [], "raisons": [],
        "mesures": {}, "panne": "", "historique": [], "journal": [], "n_fenetres": 0, "n_alertes": 0}
alerte_jusqua = 0.0
type_alerte = ""


def type_attaque(d, regles_ok, ia):
    """Nom lisible de l'attaque, déduit des mesures (pour l'opérateur et le jury)."""
    if d["debit"] > 12 or d["n_malforme"] > 0:
        return "Flood MQTT / messages étrangers"
    if "gyrophare" in regles_ok:
        return "Usurpation CAN (gyrophare)"
    if "stop" in regles_ok:
        return "Injection de commandes stop"
    if d["seq_retours"] > 0 or d["t_sauts"] > 0 or ia:
        if d["ultra_tout_libre_frac"] > 0.5:
            return "Fausse télémétrie : obstacles cachés"
        if d["pos_saut_max"] > 10 or d["cap_saut_max"] > 30:
            return "Fausse télémétrie : fausse position"
        return "Fausse télémétrie" if d["seq_retours"] > 0 else "Comportement anormal (IA)"
    return "Anomalie"


def sur_message(_c, _u, msg):
    global dernier_tele
    tr = time.time() * 1000.0
    texte = msg.payload.decode("utf-8", "replace")
    with verrou:
        if msg.topic == T_TELE:
            try:
                j = json.loads(texte)
                if not isinstance(j, dict):
                    j = {}
            except ValueError:
                j = {}                                   # illisible : compté comme « mal formé »
            j["tr"] = tr
            tele.append((tr, j))
            dernier_tele = tr
        elif msg.topic == T_CMD:
            cmds.append((tr, texte))


def analyser(client):
    global alerte_jusqua, type_alerte
    while True:
        time.sleep(F.PAS_S)
        now = time.time() * 1000.0
        w = F.FENETRE_S * 1000.0
        with verrou:
            while tele and tele[0][0] < now - 10000:
                tele.popleft()
            while cmds and cmds[0][0] < now - 10000:
                cmds.popleft()
            fen = [m for (t, m) in tele if t >= now - w]
            cm = [c for (t, c) in cmds if t >= now - w]
            silence = now - dernier_tele if dernier_tele else None
        if not fen:
            v = "attente" if silence is None or silence > 3000 else etat["verdict"]
            with verrou:
                etat.update(verdict=v if v == "attente" else etat["verdict"])
            if silence is not None and silence > 3000:
                client.publish(T_IDS, json.dumps({"alerte": False, "etat": "robot silencieux"}, separators=(",", ":")))
            continue
        x = F.calculer(fen, cm)
        d = dict(zip(F.NOMS, x))
        regles_ok = [code for (code, _txt, f) in REGLES if f(d)]
        score = float(-MODELE.score_samples(np.array([x]))[0])
        ia = score > SEUIL
        suspect = bool(regles_ok) or ia
        t = time.time()
        raisons = []
        for code in regles_ok:
            raisons.append({"source": "règle", "texte": dict((c, s) for c, s, _ in REGLES)[code]})
        if ia:
            z = ((pd.Series(d) - MOY) / ECART).abs().sort_values(ascending=False)
            for k in z.index[:3]:
                raisons.append({"source": "IA", "texte": f"{LIBELLES.get(k, k)} : {d[k]:.1f} (habituel ≈ {MOY[k]:.1f})"})
        if suspect:
            type_alerte = type_attaque(d, regles_ok, ia)
            if t > alerte_jusqua:
                etat["journal"].insert(0, {"h": time.strftime("%H:%M:%S"), "type": type_alerte,
                                           "par": " + ".join((["règles"] if regles_ok else []) + (["IA"] if ia else []))})
                del etat["journal"][12:]
                etat["n_alertes"] += 1
                print(f"\033[91m{time.strftime('%H:%M:%S')}  ALERTE : {type_alerte}  (score IA {score:.3f} / seuil {SEUIL:.3f}"
                      f"{', règles : ' + ', '.join(regles_ok) if regles_ok else ''})\033[0m", flush=True)
            alerte_jusqua = t + MAINTIEN_S
        en_alerte = t < alerte_jusqua
        with verrou:
            etat.update(verdict="attaque" if en_alerte else "normal", type=type_alerte if en_alerte else "",
                        score=score, regles=[{"code": c, "texte": s, "ok": c in regles_ok} for c, s, _ in REGLES],
                        raisons=raisons if suspect else etat["raisons"] if en_alerte else [],
                        mesures={"debit": d["debit"], "seq_retours": d["seq_retours"], "pos_saut_max": d["pos_saut_max"],
                                 "ultra_av_min": d["ultra_av_min"], "rpm_moy": d["rpm_moy"], "n_cmd": d["n_cmd"]},
                        panne="Bus CAN en défaut sur le robot : panne matérielle, pas une attaque" if d["can_non_ok_frac"] > 0 else "")
            etat["historique"].append([round(t, 2), round(score, 4), bool(regles_ok)])
            del etat["historique"][:-240]
            etat["n_fenetres"] += 1
        client.publish(T_IDS, json.dumps({"alerte": en_alerte, "type": type_alerte if en_alerte else "",
                                          "score": round(score, 4), "seuil": round(SEUIL, 4),
                                          "regles": regles_ok, "ia": ia}, ensure_ascii=False, separators=(",", ":")))  # compact : le robot cherche "alerte":true
        if not suspect and etat["n_fenetres"] % 10 == 0:
            print(f"{time.strftime('%H:%M:%S')}  normal   score IA {score:.3f} / seuil {SEUIL:.3f}   {d['debit']:.0f} msg/s", flush=True)


PAGE = r"""<!doctype html><html lang="fr"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>IDS en direct</title><style>
:root{--bg:#0B1220;--card:#121C2E;--line:#22314D;--txt:#E6EDF7;--mut:#8DA0BD;--ok:#22C55E;--bad:#EF4444;--acc:#38BDF8;--warn:#F59E0B}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--txt);font:16px/1.4 "Segoe UI",system-ui,sans-serif}
header{display:flex;align-items:center;justify-content:space-between;padding:18px 28px;border-bottom:1px solid var(--line)}
h1{margin:0;font-size:22px;letter-spacing:.3px}h1 span{color:var(--acc)}.sub{color:var(--mut);font-size:14px}
main{display:grid;grid-template-columns:1.6fr 1fr;gap:18px;padding:18px 28px}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px 18px}
.card h2{margin:0 0 10px;font-size:13px;text-transform:uppercase;letter-spacing:1.2px;color:var(--mut);font-weight:600}
#ban{grid-column:1/-1;display:flex;align-items:center;gap:22px;padding:22px 26px;border-radius:16px;transition:.3s}
#ban .dot{width:26px;height:26px;border-radius:50%;flex:none}#ban .v{font-size:40px;font-weight:800;letter-spacing:1px}
#ban .t{font-size:22px;opacity:.95}.normal{background:#0E2A1B;border:2px solid var(--ok)}.normal .dot{background:var(--ok);box-shadow:0 0 18px var(--ok)}
.attaque{background:#3A1010;border:2px solid var(--bad);animation:pulse 1s infinite}.attaque .dot{background:var(--bad);box-shadow:0 0 22px var(--bad)}
.attente{background:#1A2234;border:2px solid var(--line)}.attente .dot{background:var(--mut)}
@keyframes pulse{50%{box-shadow:0 0 0 8px rgba(239,68,68,.15)}}
canvas{width:100%;height:300px;display:block}
.leg{display:flex;gap:18px;color:var(--mut);font-size:13px;margin-top:6px}.leg i{display:inline-block;width:14px;height:3px;vertical-align:middle;margin-right:6px}
.rg{display:flex;align-items:center;gap:10px;padding:7px 0;border-bottom:1px solid var(--line);font-size:15px}.rg:last-child{border:0}
.led{width:12px;height:12px;border-radius:50%;background:#2A3A57;flex:none}.on .led{background:var(--bad);box-shadow:0 0 10px var(--bad)}.on{color:#FECACA;font-weight:600}
.big{font-size:34px;font-weight:800}.row{display:flex;gap:12px}.row .card{flex:1}
.why div{padding:6px 0;border-bottom:1px solid var(--line)}.why b{display:inline-block;min-width:52px;font-size:12px;padding:2px 6px;border-radius:6px;margin-right:8px;text-align:center}
.why .r b{background:#7F1D1D}.why .i b{background:#1E3A8A}
table{width:100%;border-collapse:collapse;font-size:14px}td{padding:6px 4px;border-bottom:1px solid var(--line)}td:first-child{color:var(--mut);width:80px}
.m{display:grid;grid-template-columns:1fr 1fr 1fr;gap:10px}.m div{background:#0E1626;border-radius:10px;padding:10px}.m span{display:block;color:var(--mut);font-size:12px}.m b{font-size:20px}
</style></head><body>
<header><div><h1>IDS <span>en direct</span> · robot r1</h1><div class="sub">Fenêtres de 1 s · 29 mesures · règles + Isolation Forest</div></div>
<div class="sub" id="cpt"></div></header>
<main>
<div id="ban" class="attente"><div class="dot"></div><div><div class="v" id="v">EN ATTENTE</div><div class="t" id="t">aucune télémétrie reçue</div></div></div>
<div class="card"><h2>Score d'anomalie de l'IA (Isolation Forest)</h2><canvas id="c" width="1100" height="300"></canvas>
<div class="leg"><span><i style="background:#38BDF8"></i>score de la fenêtre</span><span><i style="background:#F59E0B"></i>seuil appris (99e centile du normal)</span><span><i style="background:#EF4444"></i>règle déclenchée</span></div></div>
<div class="card"><h2>Niveau 1 · règles</h2><div id="rg"></div></div>
<div class="card why"><h2>Pourquoi cette alerte ?</h2><div id="why"><div style="color:var(--mut)">rien à signaler</div></div>
<h2 style="margin-top:16px">Mesures de la dernière seconde</h2><div class="m" id="mes"></div></div>
<div class="card"><h2>Journal des alertes</h2><table id="j"></table></div>
</main>
<script>
const $=id=>document.getElementById(id);
function dessin(h,seuil){const c=$("c"),g=c.getContext("2d"),W=c.width,H=c.height;g.clearRect(0,0,W,H);
 if(!h.length)return;const mx=Math.max(seuil*1.6,...h.map(p=>p[1]))*1.05,mn=Math.min(...h.map(p=>p[1]))*0.95;
 const y=v=>H-10-(v-mn)/(mx-mn)*(H-20),x=i=>i/(240-1)*W;
 g.strokeStyle="#22314D";g.lineWidth=1;for(let k=0;k<5;k++){g.beginPath();g.moveTo(0,10+k*(H-20)/4);g.lineTo(W,10+k*(H-20)/4);g.stroke()}
 const o=240-h.length;h.forEach((p,i)=>{if(p[2]){g.fillStyle="rgba(239,68,68,.25)";g.fillRect(x(i+o)-3,0,6,H)}});
 g.strokeStyle="#F59E0B";g.setLineDash([8,6]);g.lineWidth=2;g.beginPath();g.moveTo(0,y(seuil));g.lineTo(W,y(seuil));g.stroke();g.setLineDash([]);
 g.strokeStyle="#38BDF8";g.lineWidth=3;g.beginPath();h.forEach((p,i)=>{i?g.lineTo(x(i+o),y(p[1])):g.moveTo(x(i+o),y(p[1]))});g.stroke();
 h.forEach((p,i)=>{if(p[1]>seuil){g.fillStyle="#EF4444";g.beginPath();g.arc(x(i+o),y(p[1]),4,0,7);g.fill()}});}
async function maj(){try{const e=await (await fetch("/etat")).json();
 $("ban").className=e.verdict;$("v").textContent=e.verdict=="attaque"?"⚠ ATTAQUE DÉTECTÉE":e.verdict=="normal"?"✓ NORMAL":"EN ATTENTE";
 $("t").textContent=e.verdict=="attaque"?e.type:e.verdict=="normal"?"comportement conforme à ce que l'IA a appris":"aucune télémétrie reçue";
 $("cpt").innerHTML=(e.panne?`<span style="color:#F59E0B">⚠ ${e.panne}</span><br>`:"")+e.n_fenetres+" fenêtres analysées · "+e.n_alertes+" alertes";
 $("rg").innerHTML=e.regles.map(r=>`<div class="rg ${r.ok?"on":""}"><div class="led"></div>${r.texte}</div>`).join("")||"";
 $("why").innerHTML=e.raisons.length?e.raisons.map(r=>`<div class="${r.source=="IA"?"i":"r"}"><b>${r.source}</b>${r.texte}</div>`).join(""):'<div style="color:var(--mut)">rien à signaler</div>';
 const m=e.mesures;$("mes").innerHTML=m.debit===undefined?"":[["messages/s",m.debit.toFixed(0)],["séquence qui recule",m.seq_retours],["saut de position",m.pos_saut_max.toFixed(1)+" cm"],["distance avant mini",m.ultra_av_min.toFixed(0)+" cm"],["vitesse roues",m.rpm_moy.toFixed(0)+" tr/min"],["commandes reçues",m.n_cmd]].map(a=>`<div><span>${a[0]}</span><b>${a[1]}</b></div>`).join("");
 $("j").innerHTML=e.journal.map(a=>`<tr><td>${a.h}</td><td>${a.type}<br><small style="color:#8DA0BD">détectée par ${a.par}</small></td></tr>`).join("")||'<tr><td colspan=2 style="color:#8DA0BD">aucune alerte</td></tr>';
 dessin(e.historique,e.seuil);}catch(_){} }
setInterval(maj,500);maj();
</script></body></html>"""


class Web(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path.startswith("/etat"):
            with verrou:
                corps = json.dumps(etat, ensure_ascii=False).encode()
            typ = "application/json"
        else:
            corps, typ = PAGE.encode(), "text/html; charset=utf-8"
        self.send_response(200)
        self.send_header("Content-Type", typ)
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(corps)

    def log_message(self, *a):
        pass


def main():
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"ids-temps-reel-{int(time.time())}")
    c.on_message = sur_message
    c.on_connect = lambda cl, *_: cl.subscribe([(T_TELE, 0), (T_CMD, 0)])
    c.connect(BROKER, 1883, 30)
    c.loop_start()
    threading.Thread(target=analyser, args=(c,), daemon=True).start()
    print(f"IDS en temps réel : modèle chargé (seuil {SEUIL:.4f}, {len(F.NOMS)} mesures). Page : http://127.0.0.1:{PORT_WEB}", flush=True)
    ThreadingHTTPServer(("127.0.0.1", PORT_WEB), Web).serve_forever()


if __name__ == "__main__":
    main()
