# IDS : rapport d'entraînement

Sessions : 2026-12-01_attaques_mqtt_01, 2026-12-01_normal_01, 2026-12-01_normal_02, 2026-12-02_attaques_mqtt_02, 2026-12-02_normal_03

## Fenêtres (1 s, pas 0,5 s)

| Classe | Fenêtres |
|---|---|
| normal | 1190 |
| panne_can | 209 |
| panne_wifi | 116 |
| mqtt_fausse_position | 62 |
| mqtt_obstacles_caches | 62 |
| mqtt_flood | 53 |
| mqtt_injection_stop | 26 |

## Évaluation (une session normale laissée de côté à chaque fois + toutes les attaques)

### Niveau 1 : règles déterministes seules

- Fausses alertes sur le normal : **32/1190 fenêtres (2.7 %)**
- Attaques : précision **0.85**, rappel **0.89**, F1 **0.87**

| Classe | Fenêtres | Détectées | Taux |
|---|---|---|---|
| mqtt_fausse_position | 62 | 62 | 100 % |
| mqtt_flood | 53 | 53 | 100 % |
| mqtt_injection_stop | 26 | 3 | 12 % |
| mqtt_obstacles_caches | 62 | 62 | 100 % |
| normal | 1190 | 32 | 3 % |
| panne_can | 209 | 155 | 74 % |
| panne_wifi | 116 | 1 | 1 % |

| Épisode d'attaque | Session | Délai de détection |
|---|---|---|
| mqtt_fausse_position | 2026-12-01_attaques_mqtt_01 | 1.0 s |
| mqtt_obstacles_caches | 2026-12-01_attaques_mqtt_01 | 1.0 s |
| mqtt_injection_stop | 2026-12-01_attaques_mqtt_01 | 1.0 s |
| mqtt_injection_stop | 2026-12-02_attaques_mqtt_02 | non détecté |
| mqtt_flood | 2026-12-02_attaques_mqtt_02 | 1.0 s |

### Niveau 2 : Isolation Forest seul (appris sur le normal uniquement)

- Fausses alertes sur le normal : **14/1190 fenêtres (1.2 %)**
- Attaques : précision **0.90**, rappel **0.63**, F1 **0.74**

| Classe | Fenêtres | Détectées | Taux |
|---|---|---|---|
| mqtt_fausse_position | 62 | 62 | 100 % |
| mqtt_flood | 53 | 4 | 8 % |
| mqtt_injection_stop | 26 | 1 | 4 % |
| mqtt_obstacles_caches | 62 | 61 | 98 % |
| normal | 1190 | 14 | 1 % |
| panne_can | 209 | 6 | 3 % |
| panne_wifi | 116 | 5 | 4 % |

| Épisode d'attaque | Session | Délai de détection |
|---|---|---|
| mqtt_fausse_position | 2026-12-01_attaques_mqtt_01 | 1.0 s |
| mqtt_obstacles_caches | 2026-12-01_attaques_mqtt_01 | 1.0 s |
| mqtt_injection_stop | 2026-12-01_attaques_mqtt_01 | 1.5 s |
| mqtt_injection_stop | 2026-12-02_attaques_mqtt_02 | non détecté |
| mqtt_flood | 2026-12-02_attaques_mqtt_02 | 3.5 s |

### Règles + Isolation Forest (les deux niveaux ensemble)

- Fausses alertes sur le normal : **44/1190 fenêtres (3.7 %)**
- Attaques : précision **0.80**, rappel **0.89**, F1 **0.84**

| Classe | Fenêtres | Détectées | Taux |
|---|---|---|---|
| mqtt_fausse_position | 62 | 62 | 100 % |
| mqtt_flood | 53 | 53 | 100 % |
| mqtt_injection_stop | 26 | 3 | 12 % |
| mqtt_obstacles_caches | 62 | 62 | 100 % |
| normal | 1190 | 44 | 4 % |
| panne_can | 209 | 156 | 75 % |
| panne_wifi | 116 | 5 | 4 % |

| Épisode d'attaque | Session | Délai de détection |
|---|---|---|
| mqtt_fausse_position | 2026-12-01_attaques_mqtt_01 | 1.0 s |
| mqtt_obstacles_caches | 2026-12-01_attaques_mqtt_01 | 1.0 s |
| mqtt_injection_stop | 2026-12-01_attaques_mqtt_01 | 1.0 s |
| mqtt_injection_stop | 2026-12-02_attaques_mqtt_02 | non détecté |
| mqtt_flood | 2026-12-02_attaques_mqtt_02 | 1.0 s |

## Modèle final

Isolation Forest (300 arbres) entraîné sur 1059 fenêtres normales ; seuil d'alerte = 99e centile des scores normaux = 0.5819.
Fichier : `ids/modele/isolation_forest.joblib`.
