"""Scénario d'attaques CAN ÉTIQUETÉ pour le jeu de données IDS (banc d'essai isolé, nos propres cartes).
Pilote l'ESP d'attaque par son câble USB (commandes a i r b v x f j s) et publie l'étiquette sur « ids/label »
(via label.js) au moment exact où chaque attaque commence et s'arrête.
Usage : python -I scenario_can.py COM3 [avec_robot_fou]
  (lancer avec le Python de PlatformIO ; l'enregistreur collecte_ids.js doit tourner)"""
import os, subprocess, sys, time
import serial

port = sys.argv[1]
avec_fou = len(sys.argv) > 2 and sys.argv[2] == "avec_robot_fou"
ici = os.path.dirname(os.path.abspath(__file__))

ETAPES = [  # (étiquette, lettre envoyée à l'espion, durée en s)
    ("normal", "a", 20),            # « a » : espion actif, en écoute silencieuse seulement
    ("can_spoof_rouge", "r", 15),
    ("normal", "s", 15),
    ("can_spoof_blanc", "b", 15),
    ("normal", "s", 15),
    ("can_flood", "f", 10),         # flood ID 0x000 (sans effet mesuré le 02/12, gardé pour l'IDS)
    ("normal", "s", 15),
    ("can_brouillage", "j", 8),
    ("normal", "s", 20),
]
if avec_fou:  # nécessite le robot EN NAVIGATION (bouton noir), au sol, espace dégagé
    ETAPES += [("can_robot_fou", "x", 15), ("normal", "s", 20)]
ETAPES += [("normal", "i", 2)]      # « i » : espion désactivé

def label(l):
    subprocess.run(["node", os.path.join(ici, "label.js"), l], capture_output=True)

s = serial.Serial()
s.port, s.baudrate, s.timeout = port, 115200, 0.1
s.dtr = False
s.rts = False
s.open()
time.sleep(0.5)
s.reset_input_buffer()
t0 = time.time()
for etiquette, lettre, duree in ETAPES:
    label(etiquette)
    s.write(lettre.encode())
    print(f"{time.time()-t0:6.1f} s  {etiquette:18} envoi '{lettre}' ({duree} s)", flush=True)
    fin = time.time() + duree
    while time.time() < fin:
        l = s.readline()
        if l and (b">>>" in l):
            print(f"{time.time()-t0:6.1f} s    espion : {l.decode('utf-8', errors='replace').strip()}", flush=True)
s.write(b"s"); s.write(b"i")
label("normal")
s.close()
print("Scénario CAN terminé.")
