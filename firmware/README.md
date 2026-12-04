# Firmware

Trois projets PlatformIO + des tests.

| Dossier | Carte | Rôle |
|---|---|---|
| `esp32_cfm_robot/` | ESP32 « CFM » | Contrôleur principal : navigation, moteurs, odométrie, MPU-6050, Wi-Fi/MQTT, relais CAN |
| `arduino_noeud_can/` | Arduino Uno + MCP2515 | Nœud CAN : 3 ultrasons + gyrophare |
| `esp32_attaquant/` | ESP32 espion | Démo d'attaque de laboratoire sur le bus CAN (écoute / injection / brouillage) |
| `tests/` | — | Sketches de test du bus CAN |

Compiler / téléverser :
```bash
cd esp32_cfm_robot
pio run --target upload
```

Le brochage complet de chaque carte est dans le README à la racine.
