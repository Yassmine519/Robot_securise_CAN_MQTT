"""Entraînement et évaluation de l'IDS (PFE sécurité embarquée, 02/12/2026).

  ids\\.venv\\Scripts\\python.exe ids\\entrainer_ids.py

Étapes :
 1. charge toutes les sessions de ids/donnees (sauf *_ANNULE*) ;
 2. corrige les étiquettes : messages du flood arrivés en retard -> mqtt_flood ; dans le « normal », les pannes
    réelles -> panne_can (CAN perdu / bus-off) et panne_wifi (trou de télémétrie > 1,5 s ou arrêt « MQTT perdu ») ;
 3. fenêtres de 1 s (pas 0,5 s) -> features (ids/features.py) ;
 4. Isolation Forest entraîné sur le NORMAL seulement, évalué par session (une session normale laissée de côté
    à chaque fois, + toutes les sessions d'attaque) ; comparé à des RÈGLES déterministes ;
 5. sauvegarde : ids/modele/isolation_forest.joblib, ids/donnees_fenetres.csv, ids/rapport_entrainement.md
"""
import glob, json, os, sys
from collections import Counter

import numpy as np
import pandas as pd
import joblib
from sklearn.ensemble import IsolationForest

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import features as F

DONNEES = os.path.join(ICI, "donnees")
SEUIL_PERCENTILE = 99.0          # seuil d'alerte = 99e centile des scores du normal d'entraînement (~1 % de fausses alertes)


# ------------------------------------------------------------------ 1. chargement
def charger_sessions():
    sessions = {}
    for f in sorted(glob.glob(os.path.join(DONNEES, "*_telemetrie.jsonl"))):
        if "ANNULE" in f:
            continue
        nom = os.path.basename(f).replace("_telemetrie.jsonl", "")
        msgs = [json.loads(l) for l in open(f, encoding="utf-8") if l.strip()]
        f_evt = f.replace("_telemetrie.jsonl", "_evenements.jsonl")
        evts = [json.loads(l) for l in open(f_evt, encoding="utf-8") if l.strip()] if os.path.exists(f_evt) else []
        msgs.sort(key=lambda m: m["tr"])
        sessions[nom] = (msgs, evts)
    return sessions


# ------------------------------------------------------------------ 2-3. fenêtres + étiquettes
def fenetres_session(nom, msgs, evts):
    cmds = [(e["tr"], e.get("message", "")) for e in evts if e.get("type") == "cmd"]
    perdus = [e["tr"] for e in evts if e.get("type") == "event" and "MQTT perdu" in e.get("message", "")]
    lignes = []
    if not msgs:
        return lignes
    t, fin = msgs[0]["tr"], msgs[-1]["tr"]
    w, pas = F.FENETRE_S * 1000, F.PAS_S * 1000
    i0 = 0
    while t + w <= fin:
        while i0 < len(msgs) and msgs[i0]["tr"] < t:
            i0 += 1
        i1 = i0
        while i1 < len(msgs) and msgs[i1]["tr"] < t + w:
            i1 += 1
        fen = msgs[i0:i1]
        cm = [c for (tc, c) in cmds if t <= tc < t + w]
        x = F.calculer(fen, cm)
        # étiquette de la fenêtre : une attaque l'emporte sur « normal »
        etiq = [m["label"] for m in fen]
        if any("flood" in m for m in fen):
            classe = "mqtt_flood"                       # messages du flood (y compris arrivés après la fin)
        else:
            attaques = [e for e in etiq if e != "normal"]
            classe = Counter(attaques).most_common(1)[0][0] if attaques else "normal"
        if classe == "normal":
            d = dict(zip(F.NOMS, x))
            if any(t - 3000 <= tp < t + w for tp in perdus) or d["dt_max"] > 1500 or not fen:
                classe = "panne_wifi"
            elif d["can_non_ok_frac"] > 0:
                classe = "panne_can"
        lignes.append([nom, t, classe] + x)
        t += pas
    return lignes


def type_classe(c):
    if c == "normal":
        return "normal"
    if c.startswith("panne"):
        return "panne"
    return "attaque"


# ------------------------------------------------------------------ règles déterministes (niveau 1)
def regles(df):
    """Une alerte si l'une des règles est vraie. Volontairement simples et explicables."""
    return ((df["n_malforme"] > 0) |                  # message mal formé (pas le format du robot)
            (df["debit"] > 12) |                      # plus de 12 messages/s (le robot en envoie 5)
            (df["seq_retours"] > 0) |                 # numéro de séquence qui recule : deux sources
            (df["t_sauts"] > 0) |                     # horloge du robot incohérente
            (df["gyro_ecart_frac"] > 0.5) |           # couleur affichée ≠ couleur commandée (usurpation CAN)
            (df["n_cmd_stop"] >= 2))                  # rafale de commandes « stop »


# ------------------------------------------------------------------ évaluation
def episodes(df_sess):
    """Épisodes d'attaque continus : (classe, début, fin) en ms."""
    eps, cur, deb = [], None, None
    for t, c in zip(df_sess["t"], df_sess["classe"]):
        if type_classe(c) == "attaque" and c != cur:
            if cur is not None:
                eps.append((cur, deb, prev))
            cur, deb = c, t
        elif type_classe(c) != "attaque" and cur is not None:
            eps.append((cur, deb, prev)); cur = None
        prev = t
    if cur is not None:
        eps.append((cur, deb, prev))
    return eps


def evaluer(df, alerte, titre):
    n_norm = (df.type == "normal").sum()
    fp = (alerte & (df.type == "normal")).sum()
    att = df.type == "attaque"
    tp = (alerte & att).sum()
    fn = (~alerte & att).sum()
    prec = tp / (tp + fp) if tp + fp else 0.0
    rap = tp / (tp + fn) if tp + fn else 0.0
    f1 = 2 * prec * rap / (prec + rap) if prec + rap else 0.0
    lignes = [f"### {titre}", "",
              f"- Fausses alertes sur le normal : **{fp}/{n_norm} fenêtres ({100 * fp / max(n_norm, 1):.1f} %)**",
              f"- Attaques : précision **{prec:.2f}**, rappel **{rap:.2f}**, F1 **{f1:.2f}**", "",
              "| Classe | Fenêtres | Détectées | Taux |", "|---|---|---|---|"]
    for c in sorted(df.classe.unique()):
        m = df.classe == c
        lignes.append(f"| {c} | {m.sum()} | {(alerte & m).sum()} | {100 * (alerte & m).sum() / m.sum():.0f} % |")
    # délai de détection par épisode d'attaque
    delais = []
    for s in df.session.unique():
        ds = df[df.session == s]
        al = alerte[df.session == s]
        for (c, deb, fin) in episodes(ds):
            hits = ds.t[(al.values) & (ds.t.values >= deb) & (ds.t.values <= fin + 1000)]
            delais.append((s, c, (hits.min() - deb + F.FENETRE_S * 1000) / 1000 if len(hits) else None))
    lignes += ["", "| Épisode d'attaque | Session | Délai de détection |", "|---|---|---|"]
    for (s, c, d) in delais:
        lignes.append(f"| {c} | {s} | {'non détecté' if d is None else f'{d:.1f} s'} |")
    return "\n".join(lignes) + "\n"


def main():
    sessions = charger_sessions()
    lignes = []
    for nom, (msgs, evts) in sessions.items():
        lignes += fenetres_session(nom, msgs, evts)
    df = pd.DataFrame(lignes, columns=["session", "t", "classe"] + F.NOMS)
    df["type"] = df.classe.map(type_classe)
    df.to_csv(os.path.join(ICI, "donnees_fenetres.csv"), index=False)

    rapport = ["# IDS : rapport d'entraînement", "",
               f"Sessions : {', '.join(sessions)}", "",
               "## Fenêtres (1 s, pas 0,5 s)", "",
               "| Classe | Fenêtres |", "|---|---|"]
    for c, n in df.classe.value_counts().items():
        rapport.append(f"| {c} | {n} |")
    rapport.append("")

    normales = [s for s in sessions if s.split("_", 1)[1].startswith("normal")]
    attaques = [s for s in sessions if s not in normales]
    X = df[F.NOMS].values

    # ---- validation : une session normale laissée de côté à chaque fois
    alerte_if = pd.Series(False, index=df.index)
    vus = pd.Series(False, index=df.index)
    for test in normales:
        app = df.session.isin([s for s in normales if s != test]) & (df.type == "normal")
        mod = IsolationForest(n_estimators=300, random_state=0).fit(X[app])
        score_app = -mod.score_samples(X[app])
        seuil = np.percentile(score_app, SEUIL_PERCENTILE)
        cible = df.session.isin([test] + attaques)
        score = -mod.score_samples(X[cible])
        # chaque fenêtre d'attaque est évaluée par chacun des modèles : on garde un vote (≥ 1 modèle -> alerte)
        alerte_if[cible] = alerte_if[cible] | (score > seuil)
        vus[cible] = True
    ev = df[vus].copy()
    a_if = alerte_if[vus]
    a_r = regles(ev)
    rapport += ["## Évaluation (une session normale laissée de côté à chaque fois + toutes les attaques)", "",
                evaluer(ev, a_r, "Niveau 1 : règles déterministes seules"),
                evaluer(ev, a_if, "Niveau 2 : Isolation Forest seul (appris sur le normal uniquement)"),
                evaluer(ev, a_r | a_if, "Règles + Isolation Forest (les deux niveaux ensemble)")]

    # ---- modèle final : tout le normal des sessions normales
    app = df.session.isin(normales) & (df.type == "normal")
    mod = IsolationForest(n_estimators=300, random_state=0).fit(X[app])
    seuil = float(np.percentile(-mod.score_samples(X[app]), SEUIL_PERCENTILE))
    os.makedirs(os.path.join(ICI, "modele"), exist_ok=True)
    joblib.dump({"modele": mod, "seuil": seuil, "features": F.NOMS, "fenetre_s": F.FENETRE_S},
                os.path.join(ICI, "modele", "isolation_forest.joblib"))
    rapport += ["## Modèle final", "",
                f"Isolation Forest (300 arbres) entraîné sur {app.sum()} fenêtres normales ; seuil d'alerte = "
                f"{SEUIL_PERCENTILE:.0f}e centile des scores normaux = {seuil:.4f}.",
                "Fichier : `ids/modele/isolation_forest.joblib`.", ""]
    texte = "\n".join(rapport)
    open(os.path.join(ICI, "rapport_entrainement.md"), "w", encoding="utf-8").write(texte)
    print(texte)


if __name__ == "__main__":
    main()
