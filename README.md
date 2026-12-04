# Sécurité d'un robot mobile connecté — attaques CAN & MQTT + IDS par IA

**Projet de sécurité embarquée — novembre 2026.**
Un robot mobile réel qui communique par **bus CAN** en interne et par **MQTT** vers une supervision.
Nous nous sommes mis à la place d'un attaquant, **en laboratoire contrôlé**, pour évaluer sa sécurité,
puis nous l'avons défendu avec un **système de détection d'intrusion (IDS) par intelligence artificielle**.

> ⚠️ **Cadre éthique.** Toutes les attaques ont été réalisées sur **notre propre matériel**, dans un
> **réseau isolé**, à but **pédagogique**. Aucune donnée ni technique de ce dépôt ne vise un système réel.

![Le robot](docs/images/robot.jpg)

🎬 **Démonstration : [`docs/demo_finale.mp4`](docs/demo_finale.mp4)** — attaques MQTT (dashboard attaquant + robot réel en parallèle) et détection par l'IDS.

---

## Sommaire
1. [Vue d'ensemble](#1-vue-densemble)
2. [Conception électrique & câblage](#2-conception-électrique--câblage)
3. [Communications (CAN, Wi-Fi/MQTT, I²C/SPI)](#3-communications)
4. [**Sécurité — les attaques réalisées**](#4-sécurité--les-attaques-réalisées) ← cœur du projet
5. [Détection par IA (IDS)](#5-détection-par-intelligence-artificielle-ids)
6. [Contre-mesures](#6-contre-mesures)
7. [Structure du dépôt](#7-structure-du-dépôt)
8. [Mise en route](#8-mise-en-route)

---

## 1. Vue d'ensemble

Le robot est construit autour de **trois cartes** reliées par un **bus CAN**, et supervisé depuis un PC
par **Wi-Fi/MQTT**.

| Carte | Rôle | Communication |
|---|---|---|
| **ESP32 « CFM »** | Cerveau : navigation, moteurs, odométrie, centrale inertielle, liaison Wi-Fi/MQTT | CAN + Wi-Fi + I²C |
| **Arduino Uno + MCP2515** | Nœud CAN : 3 capteurs à ultrasons + gyrophare (LED) | CAN (SPI vers le MCP2515) |
| **ESP2** | Nœud CAN : capteurs de suivi de ligne | CAN |
| **PC** | Supervision : broker MQTT (aedes), dashboard Node-RED, IDS | Wi-Fi |
| **ESP32 « espion »** | *Attaquant de laboratoire* : écoute / injection sur le bus CAN | CAN + Wi-Fi (point d'accès) |

```
   Ultrasons + gyrophare        Suivi de ligne
          │                           │
      [Arduino] ──┐             ┌── [ESP2]
                  │   BUS CAN   │
                  └──► [ESP32 CFM] ◄──┘         (500 kbit/s)
                         │
                   Wi-Fi │ MQTT
                         ▼
            [Broker MQTT] ─► [Node-RED] ─► [Dashboard + IDS]   (PC)
```

---

## 2. Conception électrique & câblage

### 2.1 ESP32 « CFM » (contrôleur principal)

| Fonction | Broche(s) ESP32 | Détail |
|---|---|---|
| Moteur droit (M1) | `25` (PWM), `32` / `33` (sens) | driver à pont en H, PWM 20 kHz / 10 bits |
| Moteur gauche (M2) | `26` (PWM), `27` / `4` (sens) | idem |
| Encodeur gauche | `15` (A), `14` (B) | odométrie |
| Encodeur droit | `39` (A), `36` (B) | odométrie |
| Centrale inertielle MPU-6050 | `21` (SDA), `22` (SCL) | **I²C** — accéléromètre + gyroscope |
| Bus CAN (SN65HVD230) | `23` → CTX, `19` → CRX | **contrôleur TWAI intégré** à l'ESP32 |
| Mesure batterie | `35` | pont diviseur (ADC) |
| Bouton navigation | `17` | vers GND, pull-up interne |
| Buzzer d'alerte IDS | `16` | « + » → IO16, « − » → GND |

Paramètres mécaniques : roues Ø **65 mm**, entraxe **160 mm**. Vitesse plafonnée à **60 %** (sécurité).

> Note : le Bluetooth est désactivé (Wi-Fi et Bluetooth partagent la radio de l'ESP32 → liaison MQTT plus stable sans lui).

![ESP32 CFM](docs/images/esp32_cfm.jpg)

### 2.2 Arduino Uno + MCP2515 (nœud CAN capteurs)

| Fonction | Broche Arduino | Détail |
|---|---|---|
| MCP2515 (contrôleur CAN) | `D10` (CS) + SPI (`D11/12/13`) | transceiver vers le bus |
| Ultrason avant | `TRIG D6`, `ECHO A0` | HC-SR04 |
| Ultrason gauche | `TRIG D9`, `ECHO A3` | HC-SR04 |
| Ultrason droit | `TRIG D2`, `ECHO A4` | HC-SR04 |
| Gyrophare (LED RVB) | `R = A5`, `V = D4`, `B = D5` | signalisation d'état |

Tir des ultrasons espacé de **40 ms** (évite les interférences entre capteurs).

![Nœud CAN Arduino](docs/images/arduino_node.jpg) ![Modules CAN](docs/images/can_modules.jpg)

### 2.3 Bus CAN — terminaison

Le bus **doit** être terminé par **2 × 120 Ω** (un à chaque extrémité). Un module alimenté sans sa masse,
ou une 3ᵉ résistance de terminale, perturbe le bus (constaté pendant le projet).

---

## 3. Communications

### 3.1 Bus CAN (interne)

- Débit **500 kbit/s**, intégrité par **CRC8 (SAE J1850, polynôme 0x1D)** + **compteur** anti-rejeu applicatif.

| Identifiant | Sens | Contenu |
|---|---|---|
| `0x080` | CFM → Arduino | Couleur commandée du gyrophare + compteur + CRC8 |
| `0x150` | Arduino → CFM | 3 distances ultrasons (avant, gauche, droite) |
| `0x021` | Arduino → CFM | Couleur **réellement affichée** + état |
| `0x1F0` | CFM → bus | État du MPU (test) |
| `0x000` | *attaquant* | Trame de saturation (flood) |

> ✅ Détail de défense : la couleur **commandée** (`0x080`) et la couleur **affichée** (`0x021`) circulent
> toutes les deux → un écart révèle une usurpation.

### 3.2 Wi-Fi / MQTT (supervision)

- Broker **aedes** sur le PC, port **1883**. Le robot publie ~**5 messages/s**.

| Topic | Sens | Contenu |
|---|---|---|
| `robot/r1/telemetry` | robot → PC | pose (x, y, θ), encodeurs, MPU (gz, az), ultrasons, état CAN, gyrophare… |
| `robot/r1/cmd` | PC → robot | commandes (avance, stop, tourne…) |
| `robot/r1/status`, `/event`, `/hb`, `/path` | robot ↔ PC | état, événements, battement de cœur, trajet |
| `robot/r1/ids` | IDS → tous | verdict de l'IDS (`{"alerte": true/false, …}`) |

> ⚠️ Faiblesse étudiée : le broker n'a **ni mot de passe ni chiffrement** par défaut → tout client du réseau peut lire et publier.

### 3.3 I²C / SPI (internes à une carte)

- **I²C** : MPU-6050 lu par l'ESP32 CFM. **SPI** : MCP2515 piloté par l'Arduino.

---

## 4. Sécurité — les attaques réalisées

C'est le **cœur du projet**. Deux surfaces d'attaque : le **bus CAN** (interne) et **MQTT** (réseau).
Chaque attaque est nommée avec son terme standard, suivie de son principe et de son **résultat réel**.

### 4.1 Surface 1 — Bus CAN

| # | Attaque (type) | Principe | Résultat |
|---|---|---|---|
| 1 | **Spoofing** — usurpation du gyrophare (`0x080`) | L'espion émet des trames valides (bon compteur + CRC) en se faisant passer pour l'ESP32 | ✅ **Réussie** — gyrophare forcé au rouge/blanc ~10 s, ~200 trames/s, 0 erreur |
| 2 | **Sniffing** — écoute du bus | Le bus est partagé : l'espion lit toutes les trames en clair (mode *listen-only*, invisible) | ✅ **Réussie** — fuite des états et mesures |
| 3 | **Data Injection** — fausses distances (`0x150`) | Injecter de fausses distances pour faire tourner le robot sans fin | ⚠️ **Non testée** — module d'émission de l'espion défectueux |
| 4 | **Denial of Service** — brouillage électrique | La broche d'émission est forcée à l'état « dominant » → bus bloqué | ✅ **Réussie** — CAN perdu 8 s, plus de distances, arrêt de sécurité ; reprise seule < 2 s |
| 5 | **Denial of Service** — flood d'ID `0x000` | Saturer le bus de trames prioritaires (~3800 trames/s) | ❌ **Sans effet** — l'arbitrage du CAN laisse passer les vraies trames |

**Pourquoi le CRC ne protège pas :** son algorithme est **public**, donc l'attaquant le recalcule. Le CRC détecte les **erreurs**, pas un **attaquant**.

### 4.2 Surface 2 — MQTT

| # | Attaque (type) | Principe | Résultat |
|---|---|---|---|
| 1 | **Spoofing / Data Injection** — fausse position | Publier une fausse télémétrie sur `robot/r1/telemetry` | ✅ **Réussie** — faux trajet dessiné (débit 5 → 23 msg/s) |
| 2 | **Data Injection** — obstacles cachés | Publier des distances « voie libre » | ✅ **Réussie** — l'opérateur ne voit plus les obstacles |
| 3 | **Message Injection** — prise de contrôle | Publier des commandes sur `robot/r1/cmd` (stop, recule…) | ✅ **Réussie** — le robot obéit à l'attaquant |
| 4 | **Denial of Service** — flood du broker | Noyer le broker de messages (> 25 000) | ✅ **Réussie** — dashboard figé, robot en arrêt « MQTT perdu » |
| 5 | **Sniffing / Data Exfiltration** — trajectoires | Écoute passive : encodeurs + gyroscope + pose en clair | ⚠️ **Possible** — reconstruction du trajet sans voir le robot |

![Page de l'attaquant](docs/images/attaquant.jpg) ![Faux trajet injecté](docs/images/faux_trajet.jpg)

*À gauche : l'interface de l'ESP32 espion. À droite : un faux trajet injecté sur le dashboard de l'opérateur.*

---

## 5. Détection par intelligence artificielle (IDS)

Un IDS analyse la télémétrie **seconde par seconde** et lève une alerte en ~**1 s**.

### 5.1 Principe (deux niveaux)

- **Niveau 1 — règles explicables** : débit anormal, séquence qui recule, rafale de « stop », gyrophare usurpé…
- **Niveau 2 — Isolation Forest** : modèle entraîné **uniquement sur le comportement normal** ; signale toute anomalie.

Pour chaque fenêtre d'1 s (pas de 0,5 s), **29 mesures** sont calculées : trafic MQTT (`n_msg`, `debit`,
`n_malforme`, `dt_*`), cohérence de séquence (`seq_sauts`, `seq_retours`, `t_sauts`), cohérence physique
(`pos_saut_max`, `cap_saut_max`, `rpm_moy`…), bus CAN (`can_non_ok_frac`, `gyro_ecart_frac`…),
capteurs (ultrasons, MPU), et commandes (`n_cmd`, `n_cmd_stop`).

### 5.2 Données collectées (dans [`ids/donnees/`](ids/donnees/))

Jeu de données réel, étiqueté, enregistré sur le robot :

| Classe | Fenêtres (1 s) |
|---|---|
| normal | 1190 |
| panne CAN | 209 |
| panne Wi-Fi | 116 |
| MQTT — fausse position | 62 |
| MQTT — obstacles cachés | 62 |
| MQTT — flood | 53 |
| MQTT — injection « stop » | 26 |

### 5.3 Résultats (règles + Isolation Forest combinés)

| Attaque | Taux de détection | Délai |
|---|---|---|
| Fausse position | **100 %** | ~1 s |
| Obstacles cachés | **100 %** | ~1 s |
| Déni de service (flood) | **100 %** | ~1 s |
| Injection d'un « stop » | 12 % | — |
| Fausses alertes (normal) | 4 % | — |

**Lecture honnête :** l'injection d'un seul « stop » laisse peu de trace (ressemble à une vraie commande) ;
seule la **prévention** (authentification + ACL) la bloque. L'Isolation Forest seul rate le flood (8 %) car il
n'extrapole pas au-delà des valeurs apprises → les **règles** sont indispensables. Rapport complet :
[`ids/rapport_entrainement.md`](ids/rapport_entrainement.md).

### 5.4 En temps réel

`ids/ids_temps_reel.py` lit le broker, publie son verdict sur `robot/r1/ids`, affiche une page web de
supervision (score de l'IA, règles déclenchées, journal) et fait **sonner le buzzer** du robot (IO16).

![IDS en direct](docs/images/ids_direct.png) ![Alerte dans le dashboard](docs/images/ids_alerte.jpg)

---

## 6. Contre-mesures

| Mesure | Contre quoi | État |
|---|---|---|
| CRC8 + compteur sur le CAN | erreurs / rejeu basique | ✅ en place |
| Comparaison couleur commandée / affichée | spoofing CAN | ✅ en place |
| Battement de cœur → arrêt après 3 s | perte de liaison / DoS | ✅ en place |
| Reprise automatique du CAN < 2 s | brouillage | ✅ en place |
| IDS temps réel + buzzer | attaques MQTT | ✅ en place |
| Mot de passe + ACL sur le broker | injection / falsification MQTT | 🔜 proposé |
| Chiffrement TLS de MQTT | confidentialité (exfiltration) | 🔜 proposé |
| MAC sur les trames CAN (type SecOC) | spoofing CAN | 🔜 proposé |

---

## 7. Structure du dépôt

```
.
├── README.md                     ← ce document
├── docs/
│   ├── demo_finale.mp4           ← démonstration vidéo
│   └── images/                   ← photos et captures
├── firmware/
│   ├── esp32_cfm_robot/          ← contrôleur principal (ESP32) — PlatformIO
│   ├── arduino_noeud_can/        ← nœud CAN capteurs (Arduino) — PlatformIO
│   ├── esp32_attaquant/          ← ESP32 espion (démo d'attaque) — PlatformIO
│   └── tests/                    ← sketches de test (CAN)
├── dashboard/                    ← flows Node-RED + composants du dashboard
├── ids/                          ← détection par IA (Python)
│   ├── features.py               ← calcul des 29 mesures
│   ├── entrainer_ids.py          ← entraînement (Isolation Forest + règles)
│   ├── ids_temps_reel.py         ← IDS en direct + page web + buzzer
│   ├── modele/                   ← modèle entraîné (.joblib)
│   ├── donnees/                  ← jeu de données étiqueté
│   └── rapport_entrainement.md   ← résultats détaillés
└── outils/                       ← scripts (collecte, scénarios, étiquetage)
```

---

## 8. Mise en route

**Firmware (PlatformIO)** — pour chaque carte :
```bash
cd firmware/esp32_cfm_robot      # ou arduino_noeud_can, esp32_attaquant
pio run --target upload
```

**Dashboard (Node-RED)** : importer les flows de `dashboard/` dans Node-RED, avec un broker MQTT (aedes) sur le port 1883.

**IDS (Python)** :
```bash
cd ids
python -m venv .venv && . .venv/Scripts/activate   # Windows
pip install scikit-learn paho-mqtt numpy
python entrainer_ids.py          # (ré)entraîner
python ids_temps_reel.py         # IDS en direct → http://localhost:8090
```

---

*Projet de sécurité embarquée — novembre 2026. Toutes les attaques ont été menées sur notre propre matériel, en environnement isolé.*
