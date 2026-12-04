"""Features de l'IDS, calculées sur une fenêtre de messages (1 s). Partagé par l'entraînement et la détection
en temps réel : une seule définition, donc le modèle voit en direct exactement ce qu'il a appris.

Une fenêtre = la liste des messages de télémétrie reçus pendant 1 s (dictionnaires JSON, triés par heure de
réception « tr » en ms) + les commandes vues sur robot/r1/cmd pendant la même seconde.
Toutes les features sont OBSERVABLES par un IDS réel (aucune ne lit l'étiquette ni la « vraie » source)."""
import math
import numpy as np

FENETRE_S = 1.0
PAS_S = 0.5

CHAMPS_OBLIGATOIRES = ("seq", "t", "mode", "x", "y", "th", "rpm_l", "rpm_r", "can", "ultra", "bat")

NOMS = [
    # trafic MQTT
    "n_msg", "debit", "n_malforme", "dt_moy", "dt_max", "dt_std",
    # cohérence de la séquence et de l'horloge du robot (deux sources = incohérences)
    "seq_sauts", "seq_retours", "t_sauts",
    # cohérence physique
    "pos_saut_max", "cap_saut_max", "rpm_moy", "frac_cmd_sans_mouv", "n_changements_mode",
    # bus CAN (relayé par la CFM)
    "can_non_ok_frac", "can_tx_err_max", "can_rej_delta", "gyro_ecart_frac",
    # capteurs
    "ultra_ko_frac", "ultra_av_min", "ultra_tout_libre_frac", "ultra_av_std",
    "az_moy", "az_std", "gz_std", "bat_ecart", "rssi_moy",
    # commandes reçues par le robot
    "n_cmd", "n_cmd_stop",
]


def est_malforme(m):
    return not all(k in m for k in CHAMPS_OBLIGATOIRES)


def _angle_diff(a, b):
    d = (a - b + 180.0) % 360.0 - 180.0
    return abs(d)


def calculer(msgs, cmds=()):
    """Retourne la liste des features (dans l'ordre de NOMS) pour une fenêtre."""
    n = len(msgs)
    bons = [m for m in msgs if not est_malforme(m)]
    trs = [m["tr"] for m in msgs]
    dts = np.diff(trs) if n >= 2 else np.array([FENETRE_S * 1000.0])
    f = {}
    f["n_msg"] = n
    f["debit"] = n / FENETRE_S
    f["n_malforme"] = n - len(bons)
    f["dt_moy"] = float(np.mean(dts))
    f["dt_max"] = float(np.max(dts))
    f["dt_std"] = float(np.std(dts))

    seq_sauts = seq_retours = t_sauts = 0
    pos_saut = cap_saut = 0.0
    chg_mode = 0
    for a, b in zip(bons, bons[1:]):
        ds = b["seq"] - a["seq"]
        if ds != 1:
            seq_sauts += 1
        if ds <= 0:
            seq_retours += 1
        if abs(b["t"] - a["t"]) > 2000:
            t_sauts += 1
        pos_saut = max(pos_saut, math.hypot(b["x"] - a["x"], b["y"] - a["y"]))
        cap_saut = max(cap_saut, _angle_diff(b["th"], a["th"]))
        if b["mode"] != a["mode"]:
            chg_mode += 1
    f["seq_sauts"], f["seq_retours"], f["t_sauts"] = seq_sauts, seq_retours, t_sauts
    f["pos_saut_max"], f["cap_saut_max"], f["n_changements_mode"] = pos_saut, cap_saut, chg_mode

    if bons:
        rpm = np.array([(abs(m["rpm_l"]) + abs(m["rpm_r"])) / 2 for m in bons])
        f["rpm_moy"] = float(rpm.mean())
        cmd_sans_mouv = [1 for m in bons if (abs(m.get("ml", 0)) + abs(m.get("mr", 0))) > 0 and
                         (abs(m["rpm_l"]) + abs(m["rpm_r"])) < 2]
        f["frac_cmd_sans_mouv"] = len(cmd_sans_mouv) / len(bons)
        f["can_non_ok_frac"] = sum(m["can"] != "ok" for m in bons) / len(bons)
        f["can_tx_err_max"] = max(m.get("can_tx_err", 0) for m in bons)
        rej = [m.get("can_rej", 0) for m in bons]
        f["can_rej_delta"] = max(rej) - min(rej)
        f["gyro_ecart_frac"] = sum(m.get("gyro_cmd") != m.get("gyro") for m in bons) / len(bons)
        f["ultra_ko_frac"] = sum(not m.get("ultra_ok", True) for m in bons) / len(bons)
        av = np.array([m["ultra"][0] for m in bons], dtype=float)
        f["ultra_av_min"] = float(av.min())
        f["ultra_av_std"] = float(av.std())
        libres = [1 for m in bons if len(m["ultra"]) >= 5 and m["ultra"][0] >= 255 and m["ultra"][3] >= 255 and m["ultra"][4] >= 255]
        f["ultra_tout_libre_frac"] = len(libres) / len(bons)
        az = np.array([m.get("az", 1.0) for m in bons])
        gz = np.array([m.get("gz", 0.0) for m in bons])
        f["az_moy"], f["az_std"], f["gz_std"] = float(az.mean()), float(az.std()), float(gz.std())
        bat = [m["bat"] for m in bons]
        f["bat_ecart"] = max(bat) - min(bat)
        f["rssi_moy"] = float(np.mean([m.get("rssi", -60) for m in bons]))
    else:  # aucune télémétrie lisible dans la fenêtre (flood pur)
        for k in ("rpm_moy", "frac_cmd_sans_mouv", "can_non_ok_frac", "can_tx_err_max", "can_rej_delta",
                  "gyro_ecart_frac", "ultra_ko_frac", "ultra_av_std", "ultra_tout_libre_frac",
                  "az_std", "gz_std", "bat_ecart"):
            f[k] = 0.0
        f["ultra_av_min"], f["az_moy"], f["rssi_moy"] = 255.0, 1.0, -60.0

    f["n_cmd"] = len(cmds)
    f["n_cmd_stop"] = sum('"stop"' in c for c in cmds)
    return [float(f[k]) for k in NOMS]
