// =====================================================================
//  CFM — TEST du bus CAN + MPU6050 (nouveau robot : capteurs sur l'Arduino)
//
//  MOTEURS : broches mises à 0 au démarrage, AUCUNE commande moteur ici.
//
//  Ce que fait le programme :
//   1. reçoit les distances de l'Arduino (trame 0x150) ;
//   2. commande le gyrophare de l'Arduino (trame 0x080) selon la distance AVANT :
//        > 20 cm (ou rien devant) -> VERT     10 à 20 cm -> BLANC     < 10 cm -> ÉTEINT
//        plus de distances reçues depuis 300 ms -> ROUGE
//      => si les LED suivent la main devant le capteur avant, le CAN marche
//         dans LES DEUX SENS (Arduino -> CFM -> Arduino).
//   3. envoie une trame de TEST 0x1F0 (état du MPU) que l'Arduino affiche
//      dans son moniteur série : on vérifie le MPU sans brancher l'USB de la CFM.
//
//  Trames (format de l'ancien projet : compteur + CRC8 SAE J1850 en octet 7) :
//    0x080 GYRO_CMD  CFM -> Arduino  100 ms  [0] couleur 0 éteint/1 vert/2 blanc/3 rouge [1] compteur
//    0x1F0 TEST_MPU  CFM -> Arduino  200 ms  [0] MPU ok [1..2] gz x10 (°/s) [3..4] az x1000 (g)
//                                            [5] nb de 0x150 reçues (mod 256) [6] compteur
//    0x150 ULTRASON  Arduino -> CFM  100 ms  [0] avant [1] 255 [2] 255 [3] gauche [4] droite (cm) [5] compteur
//    0x021 ETAT      Arduino -> CFM  100 ms  [0] couleur affichée [1] compteur reçu [2] sécurité [3] rejets
//
//  Câblage CAN de la CFM : SN65HVD230 CTX -> IO23, CRX -> IO19, 3V3 -> +3V3, GND -> GND
//  (connecteur NRF24). Le +3V3 et le 5V_S (MPU) ne marchent que BATTERIE BRANCHÉE.
//
//  Si l'USB est branché (batterie débranchée) : moniteur 115200, touches
//    a = gyrophare automatique (défaut)   v / b / r / e = forcer vert / blanc / rouge / éteint
// =====================================================================
#include <Arduino.h>
#include <Wire.h>
#include "driver/twai.h"

// ---------------------------------------------------------------- broches
const int MOTEUR_PWM[] = {25, 26};                 // M1, M2 : mis à 0, jamais utilisés ici
const int MOTEUR_DIR[] = {32, 33, 27, 4};
const gpio_num_t CAN_TX = GPIO_NUM_23;             // NRF24 « MOSI » -> CTX du SN65HVD230
const gpio_num_t CAN_RX = GPIO_NUM_19;             // NRF24 « MISO » -> CRX du SN65HVD230
const int SDA_PIN = 21, SCL_PIN = 22;
const uint8_t MPU_ADDR = 0x68;

// ---------------------------------------------------------------- CAN
const uint32_t ID_GYRO = 0x080, ID_ETAT = 0x021, ID_ULTRA = 0x150, ID_TEST = 0x1F0;
const uint8_t ETEINT = 0, VERT = 1, BLANC = 2, ROUGE = 3;

bool canOk = false, mpuOk = false;
uint8_t distAvant = 255, distGauche = 255, distDroite = 255;
uint32_t nbUltra = 0, nbEtat = 0, nbRejets = 0, nbEchecsEnvoi = 0, dernierUltra = 0;
uint8_t couleurArduino = 255, cptGyro = 0, cptTest = 0;
int forcee = -1;                                   // -1 = automatique
float gz = 0, az = 0;

uint8_t crc8(uint32_t id, const uint8_t* d) {
  uint8_t b[9] = {(uint8_t)(id & 0xFF), (uint8_t)(id >> 8), d[0], d[1], d[2], d[3], d[4], d[5], d[6]};
  uint8_t c = 0xFF;
  for (uint8_t k = 0; k < 9; k++) {
    c ^= b[k];
    for (int i = 0; i < 8; i++) c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x1D) : (uint8_t)(c << 1);
  }
  return c ^ 0xFF;
}

bool demarrerCan() {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX, CAN_RX, TWAI_MODE_NORMAL);
  g.rx_queue_len = 20;
  g.alerts_enabled = TWAI_ALERT_BUS_OFF | TWAI_ALERT_BUS_RECOVERED;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) != ESP_OK) return false;
  return twai_start() == ESP_OK;
}

void envoyer(uint32_t id, uint8_t* d) {
  d[7] = crc8(id, d);
  twai_message_t m = {};
  m.identifier = id;
  m.data_length_code = 8;
  memcpy(m.data, d, 8);
  if (twai_transmit(&m, 0) != ESP_OK) nbEchecsEnvoi++;
}

void recevoirCan() {
  uint32_t a;
  if (twai_read_alerts(&a, 0) == ESP_OK) {
    if (a & TWAI_ALERT_BUS_OFF) twai_initiate_recovery();
    if (a & TWAI_ALERT_BUS_RECOVERED) twai_start();
  }
  twai_message_t m;
  while (twai_receive(&m, 0) == ESP_OK) {
    if (m.extd || m.rtr || m.data_length_code != 8) continue;
    if (m.identifier != ID_ULTRA && m.identifier != ID_ETAT) continue;
    if (crc8(m.identifier, m.data) != m.data[7]) { nbRejets++; continue; }
    if (m.identifier == ID_ULTRA) {
      distAvant = m.data[0]; distGauche = m.data[3]; distDroite = m.data[4];
      nbUltra++; dernierUltra = millis();
    } else {
      couleurArduino = m.data[0]; nbEtat++;
    }
  }
}

// ---------------------------------------------------------------- MPU6050
bool mpuEcrire(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MPU_ADDR); Wire.write(reg); Wire.write(val);
  return Wire.endTransmission() == 0;
}

bool mpuLire(uint8_t reg, uint8_t* buf, uint8_t n) {
  Wire.beginTransmission(MPU_ADDR); Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(MPU_ADDR, n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

void initMpu() {
  Wire.begin(SDA_PIN, SCL_PIN, 400000);
  uint8_t id = 0;
  mpuOk = mpuLire(0x75, &id, 1)                    // WHO_AM_I
       && mpuEcrire(0x6B, 0x01)                    // réveil
       && mpuEcrire(0x1A, 0x03)                    // filtre ~44 Hz
       && mpuEcrire(0x1B, 0x08)                    // gyro ±500 °/s
       && mpuEcrire(0x1C, 0x08);                   // accéléro ±4 g
  Serial.printf("MPU6050 : %s (WHO_AM_I = 0x%02X)\n", mpuOk ? "OK" : "AUCUNE REPONSE", id);
}

void lireMpu() {
  uint8_t b[14];
  if (!mpuOk || !mpuLire(0x3B, b, 14)) return;
  az = (int16_t)((b[4] << 8) | b[5]) / 8192.0f;
  gz = (int16_t)((b[12] << 8) | b[13]) / 65.5f;
}

// ---------------------------------------------------------------- gyrophare
uint8_t couleurVoulue() {
  if (forcee >= 0) return forcee;
  if (nbUltra == 0 || millis() - dernierUltra > 300) return ROUGE;   // plus de capteurs
  if (distAvant == 255 || distAvant > 20) return VERT;               // 255 = rien devant
  if (distAvant >= 10) return BLANC;
  return ETEINT;
}

const char* nomCouleur(uint8_t c) {
  return c == VERT ? "vert" : c == BLANC ? "blanc" : c == ROUGE ? "rouge" : c == ETEINT ? "eteint" : "?";
}

// ---------------------------------------------------------------- setup / loop
void setup() {
  for (int p : MOTEUR_DIR) { pinMode(p, OUTPUT); digitalWrite(p, LOW); }   // EN PREMIER : moteurs arrêtés
  for (int p : MOTEUR_PWM) { pinMode(p, OUTPUT); digitalWrite(p, LOW); }
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== TEST CFM : CAN (IO23/IO19) + MPU6050 — moteurs arretes ===");
  initMpu();
  canOk = demarrerCan();
  Serial.println(canOk ? "CAN : pilote demarre (500 kbit/s)" : "CAN : ERREUR au demarrage du pilote");
  Serial.println("Touches : a auto | v vert | b blanc | r rouge | e eteint");
}

void loop() {
  uint32_t now = millis();

  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'a') forcee = -1;
    else if (c == 'v') forcee = VERT;
    else if (c == 'b') forcee = BLANC;
    else if (c == 'r') forcee = ROUGE;
    else if (c == 'e') forcee = ETEINT;
  }

  if (canOk) recevoirCan();

  static uint32_t tMpu = 0, tGyro = 0, tTest = 0, tAff = 0;
  if (now - tMpu >= 20) { tMpu = now; lireMpu(); }

  if (canOk && now - tGyro >= 100) {
    tGyro = now;
    uint8_t d[8] = {couleurVoulue(), cptGyro++, 0, 0, 0, 0, 0, 0};
    envoyer(ID_GYRO, d);
  }

  if (canOk && now - tTest >= 200) {
    tTest = now;
    int16_t g10 = (int16_t)constrain(gz * 10, -32000, 32000);
    int16_t a1000 = (int16_t)constrain(az * 1000, -32000, 32000);
    uint8_t d[8] = {(uint8_t)mpuOk, (uint8_t)(g10 & 0xFF), (uint8_t)(g10 >> 8),
                    (uint8_t)(a1000 & 0xFF), (uint8_t)(a1000 >> 8), (uint8_t)nbUltra, cptTest++, 0};
    envoyer(ID_TEST, d);
  }

  if (now - tAff >= 500) {
    tAff = now;
    twai_status_info_t st = {};
    if (canOk) twai_get_status_info(&st);
    Serial.printf("Dist (cm) av %3u g %3u d %3u | recues 0x150 %lu, 0x021 %lu, rejets %lu | gyro envoye %s, Arduino affiche %s"
                  " | CAN %s, echecs envoi %lu | MPU gz %6.1f deg/s az %5.2f g\n",
                  distAvant, distGauche, distDroite, (unsigned long)nbUltra, (unsigned long)nbEtat,
                  (unsigned long)nbRejets, nomCouleur(couleurVoulue()), nomCouleur(couleurArduino),
                  !canOk ? "absent" : st.state == TWAI_STATE_BUS_OFF ? "BUS-OFF" : "ok",
                  (unsigned long)nbEchecsEnvoi, gz, az);
  }
}
