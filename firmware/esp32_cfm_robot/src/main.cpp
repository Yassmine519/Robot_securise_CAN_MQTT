// =====================================================================
//  Robot CFM Lab — Wi-Fi + MQTT + odométrie + parcours
//
//  Ce programme :
//   1. lit les capteurs : MPU6050 (I2C), 3 capteurs de ligne TCRT5000,
//      2 encodeurs (compteur PCNT), batterie ;
//   2. calcule la POSITION du robot (x, y en cm) et son CAP (degrés) :
//      distance avec les encodeurs, rotation avec le gyroscope ;
//   3. exécute des PARCOURS : rectangle, aller-retour, aléatoire ;
//   4. envoie toutes les mesures en MQTT (10 fois/s) vers Node-RED ;
//   5. reçoit des commandes par MQTT, Bluetooth ou USB.
//
//  Réglages (gardés en mémoire, même batterie débranchée), par Bluetooth ou USB :
//    #ssid <nom du Wi-Fi>      #pass <mot de passe>      #broker <IP du PC>
//    #cpr <impulsions par tour de roue>    #bat <tension batterie mesurée au multimètre>
//    #info  (état, sans le mot de passe)    #reboot
//  → si le Wi-Fi ou le PC change, on refait juste ces réglages (pas besoin de retéléverser).
//
//  Commandes (JSON, par MQTT robot/r1/cmd, Bluetooth ou USB) :
//    {"mode":"stop"}
//    {"mode":"manual","l":30,"r":30}
//    {"mode":"line","speed":30}
//    {"mode":"path","name":"rect","speed":35}     name = rect | ar | random
//    {"mode":"reset_odom"}                        remet x, y, cap à 0
//  Raccourcis Bluetooth/USB : « s » = stop, « e » = encodeurs et position à 0.
//
//  Topics MQTT : robot/r1/telemetry (mesures), robot/r1/status (online/offline),
//                robot/r1/cmd (commandes), robot/r1/event (événements), robot/r1/path (chemin prévu)
//
//  Sécurités : moteurs arrêtés au démarrage ; vitesse plafonnée à 60 % ; arrêt si la liaison
//  qui a donné l'ordre (MQTT ou Bluetooth) est perdue ; arrêt si le robot bascule ou est soulevé
//  (MPU) ; durée maximale par étape et par parcours ; commandes invalides rejetées et comptées.
//
//  NOUVEAU ROBOT (30/11/2026, copie dans nouveauROBOT/robot_mqtt) : seules les broches changent.
//  CAN TX = IO23, RX = IO19 (connecteur NRF24) ; encodeurs gauche 15/14, droite 39/36 ;
//  3 ultrasons sur l'Arduino (0x150 : 45° absents = 255, lus comme « rien devant »).
//  Bus CAN (ajouté le 16/11/2026, TWAI 500 kbit/s, module SN65HVD230). Trames :
//    0x080 GYRO_CMD  (CFM -> ESP2, 100 ms) [0] couleur 0 éteint/1 vert/2 blanc/3 rouge clign. [1] compteur [7] CRC8
//    0x140 LIGNE     (ESP2 -> CFM, 20 ms)  [0] bit0 gauche, bit1 centre, bit2 droite  [1] compteur [7] CRC8
//    0x021 ETAT_ESP2 (ESP2 -> CFM, 100 ms) [0] couleur affichée [1] compteur reçu [2] bit0 sécurité [3] rejets [7] CRC8
//  Gyrophare : vert = à l'arrêt, blanc = en mouvement, rouge clignotant = arrêt de sécurité (5 s).
//  Réglage #gyro auto|vert|blanc|rouge|off pour le tester sans faire bouger les moteurs.
//  Capteurs de ligne absents du bus depuis 100 ms -> « ligne perdue » (le suivi de ligne s'arrête).
// =====================================================================
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <Preferences.h>
#include <BluetoothSerial.h>
#include <stdarg.h>
#include "mqtt_client.h"
#include "cJSON.h"
#include "driver/pulse_cnt.h"
#include "driver/twai.h"

// ================================================================ broches
const int M1_PWM = 25, M1_DIR1 = 32, M1_DIR2 = 33;   // bornier M1 -> roue DROITE (constaté)
const int M2_PWM = 26, M2_DIR1 = 27, M2_DIR2 = 4;    // bornier M2 -> roue GAUCHE (constaté)
const int PIN_BATTERIE = 35;
// [01/12/2026] BOUTON NOIR : IO17 (connecteur gauche, libre depuis que les ultrasons sont sur l'Arduino) ; autre patte
// -> GND, pull-up interne. 1 appui = lance la navigation auto (25 %) ; 1 nouvel appui = STOP. Même sécurité que le
// dashboard : refusé sans connexion au PC, et arrêt si la connexion est perdue.
const int PIN_BOUTON_NAV = 17;
const int VITESSE_BOUTON = 25;               // % : comme le bouton « Navigation auto » du dashboard
// [02/12/2026] BUZZER ACTIF : IO16 (libre depuis que l'encodeur gauche est sur 15/14) ; « + » -> IO16, « − » -> GND.
// Bipe (200 ms / 200 ms) tant que l'IDS du PC publie {"alerte":true} sur robot/r1/ids ; se tait seul si l'IDS
// ne publie plus rien depuis 3 s.
const int PIN_BUZZER = 16;
// Capteurs de ligne déplacés sur la carte ESP 2 (16/11/2026) : leurs broches servent au CAN.
// [NOUVEAU ROBOT 30/11/2026] 15 et 36 servent maintenant aux encodeurs : CAN déplacé sur le connecteur NRF24.
const gpio_num_t CAN_TX = GPIO_NUM_23;               // NRF24 « MOSI » -> CTX du SN65HVD230   (était IO15)
const gpio_num_t CAN_RX = GPIO_NUM_19;               // NRF24 « MISO » -> CRX du SN65HVD230   (était IO36)
const int SDA_PIN = 21, SCL_PIN = 22;
// [NOUVEAU ROBOT] encodeurs câblés comme sur le robot Maze (ras-maze-robot/firmware/include/config.h)
const int ENC_G_A = 15, ENC_G_B = 14;                // encodeur roue gauche   (était 16 / 17)
const int ENC_D_A = 39, ENC_D_B = 36;                // encodeur roue droite   (était 13 / 14)

// ================================================================ réglages
#define ROBOT_ID "r1"
const char* NOM_BLUETOOTH = "Robot-CFM";
// [01/12] Bluetooth COUPÉ : Wi-Fi et Bluetooth partagent la même radio (coexistence = le Wi-Fi n'a qu'une partie du
// temps et la mise en veille Wi-Fi est imposée) -> liaison MQTT instable par le partage de connexion. Le Bluetooth ne
// servait plus (commandes par le dashboard, réglages par USB). true = le remettre (et la veille Wi-Fi redevient active).
const bool BLUETOOTH_ACTIF = false;
const uint32_t TELEMETRIE_MS = 200;           // [01/12] 5 messages/s (avant 10/s) : moins de trafic si le Wi-Fi faiblit
const int   VITESSE_MAX = 60;                 // % — plafond de sécurité
const float DIAMETRE_ROUE_MM = 65.0f;
const float ENTRAXE_MM = 160.0f;              // [NOUVEAU ROBOT] 160 mm mesuré sur le châssis Maze (était 200)
// [NOUVEAU ROBOT] sens des moteurs repris du robot Maze (L_REVERSED = R_REVERSED = true, vérifiés au test 'f').
// À REVÉRIFIER roues dans le vide. Ancien châssis : gauche false, droite true.
const bool GAUCHE_SUR_M1 = false, MOTEUR_GAUCHE_INVERSE = true, MOTEUR_DROIT_INVERSE = true;
// Sens des encodeurs : anciennes valeurs, À VÉRIFIER (pousser le robot en avant : les 2 compteurs doivent monter).
const bool ENC_GAUCHE_INVERSE = true, ENC_DROIT_INVERSE = false;

const char* TOPIC_TELEMETRY = "robot/" ROBOT_ID "/telemetry";
const char* TOPIC_STATUS    = "robot/" ROBOT_ID "/status";
const char* TOPIC_CMD       = "robot/" ROBOT_ID "/cmd";
const char* TOPIC_EVENT     = "robot/" ROBOT_ID "/event";
const char* TOPIC_PATH      = "robot/" ROBOT_ID "/path";

// ================================================================ état général
Preferences prefs;
BluetoothSerial SerialBT;
String cfgSsid, cfgPass, cfgBroker;
float  cfgCpr = 440.0f;                       // impulsions par tour de roue (à calibrer)
float  cfgBatDiv = 9.66f;                     // diviseur batterie (mesuré le 30/11 ; #bat pour affiner)
bool   btClient = false;
uint32_t cmdAccepted = 0, cmdRejected = 0, seq = 0;

enum Source { SRC_AUCUNE, SRC_USB, SRC_BT, SRC_MQTT, SRC_BOUTON };   // [01/12] SRC_BOUTON = bouton noir
Source sourceOrdre = SRC_AUCUNE;              // liaison qui a lancé le mouvement en cours

enum Mode { MODE_STOP, MODE_MANUAL, MODE_LINE, MODE_PATH, MODE_AUTO };
Mode mode = MODE_STOP;
int manualL = 0, manualR = 0, lineSpeed = 30, autoSpeed = 30;
// Navigation auto : état de la manœuvre d'évitement / de dégagement
// [NOUVEAU ROBOT 30/11/2026] A_PIVOT : pivot d'un ANGLE (gyroscope) devant un obstacle ; A_TOURNE aussi en angle
enum AutoPhase { A_ROULE, A_RECULE, A_TOURNE, A_PIVOT };
double autoCapCible = 0;      // rad : cap à atteindre pendant A_PIVOT / A_TOURNE
int autoNbPivots = 0;         // pivots « devant » d'affilée sans avoir pu rouler
AutoPhase autoPhase = A_ROULE;
uint32_t autoPhaseT = 0, autoBloqueT = 0, autoEscFenetre = 0;
int autoSensTour = 1, autoNbEsc = 0;
// [NOUVEAU ROBOT 30/11/2026] maintien de cap en ligne droite (voir pasAuto)
bool autoEnLigne = false;     // vrai pendant une ligne droite (sinon : on reprend le cap actuel comme référence)
double autoCapRef = 0;        // rad : cap à garder pendant la ligne droite en cours
uint32_t lineLostSince = 0;

// ================================================================ sortie USB + Bluetooth
void sortie(const char* fmt, ...) {
  char buf[300];
  va_list ap; va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n <= 0) return;
  if (n >= (int)sizeof buf) n = sizeof buf - 1;
  Serial.write((const uint8_t*)buf, n);
  if (btClient) SerialBT.write((const uint8_t*)buf, n);
}

// ================================================================ moteurs
int cmdG = 0, cmdD = 0;                       // dernière commande (%), positif = avancer

void pontH(int pwm, int d1, int d2, int pct) {
  pct = constrain(pct, -VITESSE_MAX, VITESSE_MAX);
  digitalWrite(d1, pct > 0 ? HIGH : LOW);
  digitalWrite(d2, pct < 0 ? HIGH : LOW);
  ledcWrite(pwm, abs(pct) * 1023 / 100);
}

void moteurs(int g, int d) {
  cmdG = constrain(g, -VITESSE_MAX, VITESSE_MAX);
  cmdD = constrain(d, -VITESSE_MAX, VITESSE_MAX);
  int gg = MOTEUR_GAUCHE_INVERSE ? -cmdG : cmdG;
  int dd = MOTEUR_DROIT_INVERSE ? -cmdD : cmdD;
  pontH(M1_PWM, M1_DIR1, M1_DIR2, GAUCHE_SUR_M1 ? gg : dd);
  pontH(M2_PWM, M2_DIR1, M2_DIR2, GAUCHE_SUR_M1 ? dd : gg);
}

void initMoteurs() {
  int s[] = {M1_DIR1, M1_DIR2, M2_DIR1, M2_DIR2};
  for (int p : s) { pinMode(p, OUTPUT); digitalWrite(p, LOW); }
  ledcAttach(M1_PWM, 20000, 10);
  ledcAttach(M2_PWM, 20000, 10);
  moteurs(0, 0);
}

// ================================================================ encodeurs (PCNT)
pcnt_unit_handle_t encUnit[2] = {nullptr, nullptr};   // [0] gauche, [1] droite
bool encOk = false;

bool initEncodeur(int idx, int pinA, int pinB) {
  // [NOUVEAU ROBOT] 36 et 39 sont des entrées SANS pull-up interne : pas d'INPUT_PULLUP sur 34..39
  pinMode(pinA, pinA >= 34 ? INPUT : INPUT_PULLUP);
  pinMode(pinB, pinB >= 34 ? INPUT : INPUT_PULLUP);
  pcnt_unit_config_t u = {};
  u.low_limit = -30000; u.high_limit = 30000; u.flags.accum_count = 1;
  if (pcnt_new_unit(&u, &encUnit[idx]) != ESP_OK) return false;
  pcnt_glitch_filter_config_t f = {}; f.max_glitch_ns = 1000;
  pcnt_unit_set_glitch_filter(encUnit[idx], &f);
  pcnt_chan_config_t ca = {}; ca.edge_gpio_num = pinA; ca.level_gpio_num = pinB;
  pcnt_chan_config_t cb = {}; cb.edge_gpio_num = pinB; cb.level_gpio_num = pinA;
  pcnt_channel_handle_t chA, chB;
  if (pcnt_new_channel(encUnit[idx], &ca, &chA) != ESP_OK) return false;
  if (pcnt_new_channel(encUnit[idx], &cb, &chB) != ESP_OK) return false;
  pcnt_channel_set_edge_action(chA, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE);
  pcnt_channel_set_level_action(chA, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
  pcnt_channel_set_edge_action(chB, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
  pcnt_channel_set_level_action(chB, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
  pcnt_unit_add_watch_point(encUnit[idx], u.high_limit);
  pcnt_unit_add_watch_point(encUnit[idx], u.low_limit);
  pcnt_unit_enable(encUnit[idx]);
  pcnt_unit_clear_count(encUnit[idx]);
  pcnt_unit_start(encUnit[idx]);
  return true;
}

int32_t encodeur(int idx) {                   // positif quand la roue fait avancer le robot
  int c = 0;
  if (encUnit[idx]) pcnt_unit_get_count(encUnit[idx], &c);
  bool inv = idx == 0 ? ENC_GAUCHE_INVERSE : ENC_DROIT_INVERSE;
  return inv ? -c : c;
}

// ================================================================ MPU6050 (ou compatible, ex. WHO_AM_I 0x74)
uint8_t mpuAddr = 0x68, mpuId = 0;
bool mpuOk = false;
uint32_t mpuErr = 0;
// [NOUVEAU ROBOT 30/11/2026] MPU monté PUCE VERS LE BAS (comme sur le robot Maze, GYRO_SIGN = -1) :
// on inverse l'axe Z de l'accéléromètre ET du gyroscope. Sinon az ≈ -1 g et la sécurité
// « robot soulevé » (az < 0,3 g) couperait les moteurs en permanence. Puce vers le haut -> false.
const bool MPU_RETOURNE = true;
float ax = 0, ay = 0, az = 0, gx = 0, gy = 0, gz = 0, tempC = 0;
float biaisGz = 0;                            // décalage du gyroscope z (calibré à l'arrêt)
// Compensation de l'inclinaison du module (monté penché d'environ 12° sur le robot, 10/11/2026) :
// au repos, l'accéléromètre donne la direction de la VERTICALE (vecteur u). La rotation du robot
// sur le sol = rotation autour de cette verticale = produit scalaire u · (gyroscope - biais).
// Sans cette correction, un gyroscope penché de 12° sous-estime les virages d'environ 2,5 %.
float biaisGx = 0, biaisGy = 0;
float ux = 0, uy = 0, uz = 1;                 // verticale vue par le capteur (vecteur unitaire)
float inclinaisonDeg = 0;                     // inclinaison du module par rapport à l'horizontale

// Vitesse de rotation du robot autour de la verticale (°/s), + = vers la gauche
float vitesseLacet() {
  return ux * (gx - biaisGx) + uy * (gy - biaisGy) + uz * (gz - biaisGz);
}

bool mpuW(uint8_t r, uint8_t v) { Wire.beginTransmission(mpuAddr); Wire.write(r); Wire.write(v); return Wire.endTransmission() == 0; }
bool mpuR(uint8_t r, uint8_t* b, uint8_t n) {
  Wire.beginTransmission(mpuAddr); Wire.write(r);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(mpuAddr, n) != n) return false;
  for (uint8_t i = 0; i < n; i++) b[i] = Wire.read();
  return true;
}

bool initMpu() {
  const uint8_t adr[] = {0x68, 0x69};
  for (uint8_t a : adr) {
    mpuAddr = a;
    if (!mpuR(0x75, &mpuId, 1)) continue;
    mpuOk = mpuW(0x6B, 0x01) && mpuW(0x1A, 0x03) && mpuW(0x1B, 0x08) && mpuW(0x1C, 0x08);
    if (mpuOk) return true;
  }
  return false;
}

bool lireMpu() {
  uint8_t b[14];
  if (!mpuOk || !mpuR(0x3B, b, 14)) { if (mpuOk) mpuErr++; return false; }
  auto v = [&](int i) { return (int16_t)((b[i] << 8) | b[i + 1]); };
  ax = v(0) / 8192.0f; ay = v(2) / 8192.0f; az = v(4) / 8192.0f;
  tempC = (mpuId == 0x68) ? v(6) / 340.0f + 36.53f : v(6) / 333.87f + 21.0f;
  gx = v(8) / 65.5f; gy = v(10) / 65.5f; gz = v(12) / 65.5f;
  if (MPU_RETOURNE) { az = -az; gz = -gz; }   // [NOUVEAU ROBOT] puce vers le bas : az ≈ +1 g à plat
  return true;
}

// Robot IMMOBILE (bloquant, moteurs arrêtés) : biais des 3 axes du gyroscope + direction de la verticale
void calibrerGyro(int ms) {
  double sgx = 0, sgy = 0, sgz = 0, sax = 0, say = 0, saz = 0; int n = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < (uint32_t)ms) {
    if (lireMpu()) { sgx += gx; sgy += gy; sgz += gz; sax += ax; say += ay; saz += az; n++; }
    delay(5);
  }
  if (n <= 20) return;
  biaisGx = sgx / n; biaisGy = sgy / n; biaisGz = sgz / n;
  float mx = sax / n, my = say / n, mz = saz / n, norme = sqrtf(mx * mx + my * my + mz * mz);
  if (norme > 0.8f && norme < 1.2f) {                 // robot bien immobile (≈ 1 g) : verticale fiable
    ux = mx / norme; uy = my / norme; uz = mz / norme;
    inclinaisonDeg = acosf(constrain(fabsf(uz), 0.0f, 1.0f)) * RAD_TO_DEG;
  }
}

// ================================================================ capteurs de ligne + batterie
uint8_t ligne[3] = {0, 0, 0};
int lignePos = 0; bool ligneLost = true;
float batV = 0, batmV = 0;

// ================================================================ bus CAN (TWAI)
const uint32_t ID_GYRO_CMD = 0x080, ID_ETAT_ESP2 = 0x021, ID_LIGNE = 0x140, ID_ULTRA = 0x150;
uint8_t  ultra[5] = {255, 255, 255, 255, 255};   // distances cm reçues de l'Arduino (av, av-g, av-d, g, d)
uint32_t ultraMs = 0;
enum Couleur : uint8_t { C_ETEINT = 0, C_VERT = 1, C_BLANC = 2, C_ROUGE = 3 };
bool     canOk = false;
uint8_t  ligneBits = 0;                       // dernière trame LIGNE valide
uint32_t ligneRecueMs = 0, etatEsp2Ms = 0;
uint8_t  couleurEsp2 = C_ETEINT, esp2Securite = 1, esp2Rejets = 0, compteurGyro = 0;
uint32_t canRejets = 0, canTrames = 0, canEchecsEnvoi = 0;
int      gyroForce = -1;                      // -1 = automatique, sinon couleur imposée par #gyro
uint32_t alarmeJusqua = 0;                    // rouge clignotant jusqu'à cet instant (arrêt de sécurité)

uint8_t crc8(uint32_t id, const uint8_t* d) {  // CRC8 SAE J1850 sur l'ID (2 octets) + octets 0 à 6
  uint8_t buf[9] = {(uint8_t)(id & 0xFF), (uint8_t)(id >> 8), d[0], d[1], d[2], d[3], d[4], d[5], d[6]};
  uint8_t crc = 0xFF;
  for (uint8_t b : buf) {
    crc ^= b;
    for (int i = 0; i < 8; i++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x1D) : (uint8_t)(crc << 1);
  }
  return crc ^ 0xFF;
}

const char* nomCouleur(uint8_t c) {
  switch (c) { case C_VERT: return "vert"; case C_BLANC: return "blanc"; case C_ROUGE: return "rouge"; default: return "eteint"; }
}

bool demarrerCan() {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX, CAN_RX, TWAI_MODE_NORMAL);
  g.tx_queue_len = 8;
  g.rx_queue_len = 32;
  g.alerts_enabled = TWAI_ALERT_BUS_OFF | TWAI_ALERT_BUS_RECOVERED;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) != ESP_OK) return false;
  return twai_start() == ESP_OK;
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
    if (m.identifier != ID_LIGNE && m.identifier != ID_ETAT_ESP2 && m.identifier != ID_ULTRA) continue;
    if (crc8(m.identifier, m.data) != m.data[7]) { canRejets++; continue; }
    canTrames++;
    if (m.identifier == ID_LIGNE) { ligneBits = m.data[0] & 0x07; ligneRecueMs = millis(); }
    else if (m.identifier == ID_ULTRA) { for (int i = 0; i < 5; i++) ultra[i] = m.data[i]; ultraMs = millis(); }
    else { couleurEsp2 = m.data[0]; esp2Securite = m.data[2] & 1; esp2Rejets = m.data[3]; etatEsp2Ms = millis(); }
  }
}

bool ligneCanOk() { return ligneRecueMs && millis() - ligneRecueMs < 100; }
bool esp2Ok()     { return etatEsp2Ms && millis() - etatEsp2Ms < 300; }
bool ultraOk()    { return ultraMs && millis() - ultraMs < 300; }

uint8_t couleurVoulue() {
  if (gyroForce >= 0) return (uint8_t)gyroForce;
  if (millis() < alarmeJusqua) return C_ROUGE;
  return mode == MODE_STOP ? C_VERT : C_BLANC;
}

void envoyerGyro() {
  twai_message_t m = {};
  m.identifier = ID_GYRO_CMD;
  m.data_length_code = 8;
  m.data[0] = couleurVoulue();
  m.data[1] = compteurGyro++;
  m.data[7] = crc8(m.identifier, m.data);
  if (twai_transmit(&m, 0) != ESP_OK) canEchecsEnvoi++;
}

void lireLigne() {                            // capteurs reçus par CAN (1 = noir)
  if (!ligneCanOk()) { ligne[0] = ligne[1] = ligne[2] = 0; ligneLost = true; return; }
  long sum = 0; int n = 0;
  for (int i = 0; i < 3; i++) {
    ligne[i] = (ligneBits >> i) & 1;
    if (ligne[i]) { sum += (i - 1) * 1000; n++; }
  }
  ligneLost = n == 0;
  if (!ligneLost) lignePos = sum / n;
}

// ================================================================ odométrie
// Distance : encodeurs. Rotation : gyroscope (meilleur quand les roues patinent),
// encodeurs si le MPU est absent. Repère : x vers l'avant au départ, y vers la gauche,
// cap en degrés, positif = tourné vers la gauche.
double posX = 0, posY = 0, cap = 0, capEnc = 0, distTot = 0;   // mm, mm, rad, rad, mm
float vitLin = 0;                             // vitesse d'avance mesurée (mm/s, filtrée)
int32_t odoPrecG = 0, odoPrecD = 0;
float rpmG = 0, rpmD = 0;

float mmParImpulsion() { return PI * DIAMETRE_ROUE_MM / cfgCpr; }

void resetOdometrie() {
  posX = posY = cap = capEnc = distTot = 0;
  odoPrecG = encodeur(0); odoPrecD = encodeur(1);
}

void majOdometrie(float dt) {
  int32_t eg = encodeur(0), ed = encodeur(1);
  float dG = (eg - odoPrecG) * mmParImpulsion(), dD = (ed - odoPrecD) * mmParImpulsion();
  odoPrecG = eg; odoPrecD = ed;
  float d = (dG + dD) / 2;
  if (dt > 0) vitLin = 0.7f * vitLin + 0.3f * (d / dt);
  float dthEnc = (dD - dG) / ENTRAXE_MM;
  float dth = mpuOk ? vitesseLacet() * DEG_TO_RAD * dt : dthEnc;
  double capMilieu = cap + dth / 2;
  posX += d * cos(capMilieu);
  posY += d * sin(capMilieu);
  cap += dth; capEnc += dthEnc; distTot += fabs(d);
}

float degNorm(float a) { while (a > 180) a -= 360; while (a < -180) a += 360; return a; }

// Odométrie sur le bus (0x110) : x, y (cm) et cap (deg) -> un nœud peut tracer le déplacement.
// [0-1] x int16  [2-3] y int16  [4-5] cap int16  [6] compteur  [7] CRC8
uint8_t compteurOdo = 0;
void envoyerOdo() {
  twai_message_t m = {};
  m.identifier = 0x110;
  m.data_length_code = 8;
  int16_t x = (int16_t)(posX / 10), y = (int16_t)(posY / 10), cp = (int16_t)degNorm(cap * RAD_TO_DEG);
  m.data[0] = x & 0xFF;  m.data[1] = (x >> 8) & 0xFF;
  m.data[2] = y & 0xFF;  m.data[3] = (y >> 8) & 0xFF;
  m.data[4] = cp & 0xFF; m.data[5] = (cp >> 8) & 0xFF;
  m.data[6] = compteurOdo++;
  m.data[7] = crc8(m.identifier, m.data);
  twai_transmit(&m, 0);
}

// ================================================================ parcours
struct Etape { char type; float val; };       // 'A' = avancer (mm), 'T' = tourner (degrés, + = gauche)
Etape plan[24];
int nPlan = 0, etape = -1;
String nomParcours = "";
int vitesseParcours = 30;
enum PhaseP { P_CALIB, P_ROULE, P_FREIN, P_CORR, P_PAUSE, P_FINI };
PhaseP phase = P_FINI;
uint32_t tPhase = 0, tDebutParcours = 0;
// Freinage : courte impulsion en sens inverse (commande normale du pont en H, sans risque)
// au lieu de couper les moteurs, pour que le robot ne continue pas sur sa lancée
// (1er essai du 10/11/2026 : +3,5 cm sur chaque ligne droite, +5° sur chaque virage).
int freinG = 0, freinD = 0;
uint32_t dureeFrein = 0;
bool freinRotation = false;
// Cap de référence ABSOLU (rad, continu) : mémorisé au départ, chaque virage le décale de sa valeur.
// Virages et lignes droites visent ce cap -> les petites erreurs ne s'additionnent plus d'un coin à l'autre.
double capRef = 0;
int nCorrections = 0;                         // corrections fines déjà faites sur le virage en cours
const float TOLERANCE_VIRAGE = 1.5f;          // degrés
float erreurCapDeg() { return (capRef - cap) * RAD_TO_DEG; }   // + = il faut tourner à gauche
int32_t encDebG = 0, encDebD = 0;
double capDebut = 0, capCumul = 0, capPrecTour = 0;
char texteEtape[48] = "";

// Chemin prévu (géométrie idéale) : envoyé au dashboard pour le comparer au chemin réel
void publierCheminPrevu();

void ajouter(char t, float v) { if (nPlan < 24) plan[nPlan++] = {t, v}; }

void construireParcours(const String& nom) {
  nPlan = 0;
  if (nom == "rect") {                          // rectangle 50 x 30 cm, retour au départ
    for (int i = 0; i < 2; i++) { ajouter('A', 500); ajouter('T', -90); ajouter('A', 300); ajouter('T', -90); }
  } else if (nom == "ar") {                     // aller-retour 50 cm
    ajouter('A', 500); ajouter('T', 180); ajouter('A', 500); ajouter('T', 180);
  } else {                                      // « random » : 5 segments au hasard dans un carré de 80 cm
    const float BOITE = 400;                    // ±40 cm autour du point de départ
    float x = posX, y = posY, c = cap * RAD_TO_DEG;
    ajouter('A', 250);
    x += 250 * cos(c * DEG_TO_RAD); y += 250 * sin(c * DEG_TO_RAD);
    for (int k = 0; k < 5; k++) {
      float a = 0, d = 0; bool ok = false;
      for (int essai = 0; essai < 30 && !ok; essai++) {
        a = (float)(esp_random() % 241) - 120;          // -120 … +120°
        if (fabs(a) < 30) continue;
        d = 150 + (esp_random() % 201);                 // 15 … 35 cm
        float c2 = (c + a) * DEG_TO_RAD;
        float x2 = x + d * cos(c2), y2 = y + d * sin(c2);
        ok = fabs(x2 - posX) <= BOITE && fabs(y2 - posY) <= BOITE;
      }
      if (!ok) {                                         // repli : on revient vers le départ
        a = degNorm(atan2(posY - y, posX - x) * RAD_TO_DEG - c);
        d = min(300.0f, (float)hypot(posX - x, posY - y));
      }
      ajouter('T', roundf(a)); ajouter('A', roundf(d));
      c += a; x += d * cos(c * DEG_TO_RAD); y += d * sin(c * DEG_TO_RAD);
    }
  }
}

void evenement(const char* fmt, ...);

void arreter(const char* raison) {
  bool bougeait = mode != MODE_STOP;
  mode = MODE_STOP;
  moteurs(0, 0);
  if (phase != P_FINI) { phase = P_FINI; etape = -1; }
  sourceOrdre = SRC_AUCUNE;
  if (bougeait) evenement("STOP : %s", raison);
  // Arrêt de sécurité (pas un ordre de l'utilisateur) -> gyrophare rouge clignotant pendant 5 s
  bool volontaire = !strncmp(raison, "commande", 8) || !strncmp(raison, "remise", 6) ||
                    !strncmp(raison, "passage", 7) || !strncmp(raison, "redemarrage", 11);
  if (bougeait && !volontaire) alarmeJusqua = millis() + 5000;
}

void demarrerEtape() {
  encDebG = encodeur(0); encDebD = encodeur(1);
  capDebut = cap; capCumul = 0; capPrecTour = cap;
  const Etape& e = plan[etape];
  if (e.type == 'T') capRef += e.val * DEG_TO_RAD;            // nouveau cap absolu visé
  nCorrections = 0;
  if (e.type == 'A') snprintf(texteEtape, sizeof texteEtape, "%d/%d avance %.0f cm", etape + 1, nPlan, e.val / 10);
  else               snprintf(texteEtape, sizeof texteEtape, "%d/%d tourne %+.0f deg", etape + 1, nPlan, e.val);
  phase = P_ROULE; tPhase = millis();
  evenement("parcours %s : etape %s", nomParcours.c_str(), texteEtape);
}

void lancerParcours(const String& nom, int vitesse, Source src) {
  moteurs(0, 0);
  nomParcours = (nom == "rect" || nom == "ar") ? nom : String("random");
  vitesseParcours = constrain(vitesse, 20, VITESSE_MAX);
  construireParcours(nomParcours);
  mode = MODE_PATH; sourceOrdre = src;
  phase = P_CALIB; tPhase = millis(); tDebutParcours = millis(); etape = -1;
  snprintf(texteEtape, sizeof texteEtape, "calibration gyro (ne pas toucher)");
  evenement("parcours %s lance (%d etapes, vitesse %d %%)", nomParcours.c_str(), nPlan, vitesseParcours);
  publierCheminPrevu();
}

// Appelé à 100 Hz en mode parcours
void pasParcours() {
  uint32_t now = millis();
  if (now - tDebutParcours > 120000) { arreter("parcours trop long (> 2 min)"); return; }
  switch (phase) {
    case P_CALIB:                              // le robot est immobile : on mesure le biais du gyro
      calibrerGyro(800);
      capRef = cap;                            // cap de départ = référence de tout le parcours
      etape = 0; demarrerEtape();
      break;

    case P_ROULE: {
      const Etape& e = plan[etape];
      int V = vitesseParcours;
      if (e.type == 'A') {
        float fait = ((encodeur(0) - encDebG) + (encodeur(1) - encDebD)) / 2.0f * mmParImpulsion();
        float reste = e.val - fait;
        // garder le cap ABSOLU visé (correction proportionnelle, gain 3 %/degré)
        float err = erreurCapDeg();
        int corr = constrain((int)(3.0f * err), -15, 15);
        int v = V;
        if (fait < 60) v = map((long)fait, 0, 60, 22, V);            // démarrage progressif
        if (reste < 150) v = map((long)max(reste, 0.0f), 0, 150, 20, V); // ralentissement dès 15 cm
        v = constrain(v, 20, V);
        moteurs(v - corr, v + corr);
        uint32_t maxMs = 4000 + (uint32_t)(e.val / 40.0f * 1000);   // largement > durée normale
        // arrêt anticipé léger (2e essai : 0,045 s -> 2,5 cm trop court ; le frein arrête net)
        float vit = fabs(vitLin);                                     // mm/s
        if (reste <= max(3.0f, vit * 0.01f)) {
          freinRotation = false;
          int f = constrain(12 + (int)(vit / 20), 15, 30);            // force du freinage (%)
          freinG = freinD = -f;
          dureeFrein = constrain((uint32_t)(vit / 5), 20, 80);         // ms
          phase = P_FREIN; tPhase = now;
        }
        else if (now - tPhase > maxMs) arreter("etape trop longue (roues bloquees ?)");
      } else {
        float erreur = erreurCapDeg();                               // écart au cap absolu visé
        int s = e.val > 0 ? 1 : -1;                                 // + = vers la gauche
        float reste = s * erreur;                                   // < 0 = cible dépassée
        int vt = max((int)(V * 0.8f), 24);
        if (reste < 35) vt = 20;                                      // ralentir dès 35° de la cible
        moteurs(-s * vt, s * vt);
        float w = fabs(vitesseLacet());                               // vitesse de rotation (°/s)
        if (reste <= max(2.0f, w * 0.035f)) {                         // arrêt anticipé
          freinRotation = true;
          int f = constrain(12 + (int)(w / 15), 15, 30);
          freinG = s * f; freinD = -s * f;                            // rotation inverse
          dureeFrein = constrain((uint32_t)(w / 4), 20, 70);
          phase = P_FREIN; tPhase = now;
        }
        else if (now - tPhase > 7000) arreter("rotation trop longue (roues bloquees ?)");
      }
      break;
    }

    case P_FREIN: {                            // impulsion inverse, arrêtée dès que le robot est immobile
      bool immobile = freinRotation ? fabs(vitesseLacet()) < 15 : fabs(vitLin) < 25;
      if (now - tPhase >= dureeFrein || (now - tPhase >= 15 && immobile)) {
        moteurs(0, 0); phase = P_PAUSE; tPhase = now;
      } else moteurs(freinG, freinD);
      break;
    }

    case P_CORR: {                             // petite correction lente vers le cap visé
      float e = erreurCapDeg();
      int s = e > 0 ? 1 : -1;
      if (fabs(e) <= 0.8f || s != freinG || now - tPhase > 500) {  // freinG mémorise le sens de départ
        moteurs(0, 0); phase = P_PAUSE; tPhase = now;
      } else moteurs(-s * 21, s * 21);
      break;
    }

    case P_PAUSE:                              // laisse le robot se stabiliser entre deux étapes
      if (now - tPhase >= 300 && plan[etape].type == 'T' && fabs(erreurCapDeg()) > TOLERANCE_VIRAGE && nCorrections < 3) {
        nCorrections++;                        // virage pas assez précis : correction fine
        freinG = erreurCapDeg() > 0 ? 1 : -1;
        phase = P_CORR; tPhase = now;
        break;
      }
      if (now - tPhase >= 400) {
        if (plan[etape].type == 'T' && nCorrections)
          evenement("virage corrige %d fois, erreur finale %.1f deg", nCorrections, erreurCapDeg());
        if (++etape < nPlan) demarrerEtape();
        else {
          phase = P_FINI; mode = MODE_STOP; sourceOrdre = SRC_AUCUNE;
          snprintf(texteEtape, sizeof texteEtape, "termine");
          evenement("parcours %s TERMINE : x=%.1f cm y=%.1f cm cap=%.0f deg, %.0f cm parcourus",
                    nomParcours.c_str(), posX / 10, posY / 10, degNorm(cap * RAD_TO_DEG), distTot / 10);
        }
      }
      break;

    case P_FINI:
      break;
  }
}

// ================================================================ MQTT
esp_mqtt_client_handle_t mqtt = nullptr;
volatile bool mqttConnected = false;
portMUX_TYPE cmdMux = portMUX_INITIALIZER_UNLOCKED;
char cmdBuf[256];
volatile bool cmdPending = false;

// [NOUVEAU ROBOT 30/11/2026] SÉCURITÉ : envoi MQTT NON BLOQUANT + battement de cœur.
// Avant : loop() appelait esp_mqtt_client_publish(), qui BLOQUE jusqu'à ~10 s si le PC disparaît du réseau
// (vu le 30/11 : le PC est passé sur un autre Wi-Fi) -> navigation, CAN et moteurs figés : le robot roulait à
// l'aveugle et ne pouvait plus être arrêté. Maintenant :
//  - loop() dépose les messages dans une FILE (sans jamais attendre) ; une tâche à part les envoie ;
//  - le robot publie un battement de cœur sur robot/r1/hb toutes les 0,5 s et s'y abonne : s'il ne le reçoit
//    plus en retour depuis HB_DELAI_MS (broker ou PC injoignable), il S'ARRÊTE (sécurité dans loop()).
const char* TOPIC_HB = "robot/" ROBOT_ID "/hb";
const uint32_t HB_PERIODE_MS = 500, HB_DELAI_MS = 3000;
volatile uint32_t dernierEchoMs = 0;          // dernier battement de cœur revenu par le broker
// [02/12/2026] alerte de l'IDS (PC) -> buzzer
const char* TOPIC_IDS = "robot/" ROBOT_ID "/ids";
const uint32_t IDS_SILENCE_MS = 3000;
volatile bool idsAlerte = false;
volatile uint32_t idsMs = 0;                  // dernier message reçu de l'IDS
struct MsgMqtt { uint8_t qos, retain; char topic[40]; char data[1200]; };
QueueHandle_t fileMqtt = nullptr;
SemaphoreHandle_t mutexMqtt = nullptr;        // protège le client pendant un envoi / une reconfiguration
uint32_t mqttMsgPerdus = 0;                   // file pleine (réseau lent) : message abandonné

bool liaisonMqttOk() { return mqttConnected && millis() - dernierEchoMs < HB_DELAI_MS; }

// Appelée depuis loop() uniquement : ne bloque JAMAIS.
void envoyerMqtt(const char* topic, const char* data, int qos, int retain) {
  if (!fileMqtt || !mqttConnected) return;
  static MsgMqtt m;
  m.qos = qos; m.retain = retain;
  strncpy(m.topic, topic, sizeof m.topic - 1); m.topic[sizeof m.topic - 1] = '\0';
  strncpy(m.data, data, sizeof m.data - 1); m.data[sizeof m.data - 1] = '\0';
  if (xQueueSend(fileMqtt, &m, 0) != pdTRUE) mqttMsgPerdus++;
}

void tacheEnvoiMqtt(void*) {                  // tâche à part : c'est ELLE qui attend le réseau, pas la navigation
  static MsgMqtt m;
  for (;;) {
    if (xQueueReceive(fileMqtt, &m, portMAX_DELAY) != pdTRUE) continue;
    xSemaphoreTake(mutexMqtt, portMAX_DELAY);
    if (mqtt && mqttConnected) esp_mqtt_client_publish(mqtt, m.topic, m.data, 0, m.qos, m.retain);
    xSemaphoreGive(mutexMqtt);
  }
}

void mqttEvent(void*, esp_event_base_t, int32_t id, void* data) {
  esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
  switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
      mqttConnected = true;
      dernierEchoMs = millis();                 // délai de grâce : le 1er écho arrive dans ~0,5 s
      esp_mqtt_client_subscribe(mqtt, TOPIC_CMD, 1);
      esp_mqtt_client_subscribe(mqtt, TOPIC_HB, 0);
      esp_mqtt_client_subscribe(mqtt, TOPIC_IDS, 0);
      esp_mqtt_client_publish(mqtt, TOPIC_STATUS, "online", 0, 1, 1);
      break;
    case MQTT_EVENT_DISCONNECTED:
      mqttConnected = false;
      break;
    case MQTT_EVENT_DATA:
      if (e->topic_len == (int)strlen(TOPIC_HB) && !strncmp(e->topic, TOPIC_HB, e->topic_len)) {
        dernierEchoMs = millis();               // notre battement de cœur est revenu : liaison OK
        break;
      }
      if (e->topic_len == (int)strlen(TOPIC_IDS) && !strncmp(e->topic, TOPIC_IDS, e->topic_len)) {
        // verdict de l'IDS : on cherche seulement "alerte":true (jamais traité comme une commande)
        bool a = false;
        for (int i = 0; i + 13 <= e->data_len; i++)
          if (!strncmp(e->data + i, "\"alerte\":true", 13)) { a = true; break; }
        idsAlerte = a;
        idsMs = millis();
        break;
      }
      if (e->data_len > 0 && e->data_len < (int)sizeof(cmdBuf) && e->current_data_offset == 0) {
        portENTER_CRITICAL(&cmdMux);
        memcpy(cmdBuf, e->data, e->data_len);
        cmdBuf[e->data_len] = '\0';
        cmdPending = true;
        portEXIT_CRITICAL(&cmdMux);
      } else cmdRejected++;
      break;
    default: break;
  }
}

String uriBroker() {
  if (cfgBroker.length() == 0) return "";
  if (cfgBroker.startsWith("mqtt://")) return cfgBroker;
  return "mqtt://" + cfgBroker + ":1883";
}

void demarrerMqtt() {
  if (!fileMqtt) {                                 // [NOUVEAU ROBOT] file + tâche d'envoi, créées une seule fois
    fileMqtt = xQueueCreate(4, sizeof(MsgMqtt));
    mutexMqtt = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(tacheEnvoiMqtt, "envoiMqtt", 4096, nullptr, 1, nullptr, 0);
  }
  xSemaphoreTake(mutexMqtt, portMAX_DELAY);        // pas d'envoi pendant qu'on recrée le client
  if (mqtt) { esp_mqtt_client_stop(mqtt); esp_mqtt_client_destroy(mqtt); mqtt = nullptr; mqttConnected = false; }
  xSemaphoreGive(mutexMqtt);
  String uri = uriBroker();
  if (uri.length() == 0 || cfgSsid.length() == 0) return;   // rien à faire sans Wi-Fi ni broker
  static char uriBuf[96];
  strncpy(uriBuf, uri.c_str(), sizeof uriBuf - 1);
  esp_mqtt_client_config_t cfg = {};
  cfg.broker.address.uri = uriBuf;
  cfg.credentials.client_id = "robot-" ROBOT_ID;
  cfg.session.keepalive = 10;
  // [01/12] PAS de network.timeout_ms réduit : à 2 s (essai du 30/11), l'ouverture de la connexion échouait par le
  // partage de connexion du téléphone (« esp-tls: select() timeout ») -> déconnexions en boucle. Délai par défaut (10 s) :
  // sans danger maintenant, car seule la tâche d'envoi attend ; la sécurité vient du battement de cœur (arrêt en 3 s).
  cfg.session.last_will.topic = TOPIC_STATUS;
  cfg.session.last_will.msg = "offline";
  cfg.session.last_will.qos = 1;
  cfg.session.last_will.retain = 1;
  mqtt = esp_mqtt_client_init(&cfg);
  esp_mqtt_client_register_event(mqtt, (esp_mqtt_event_id_t)ESP_EVENT_ANY_ID, mqttEvent, nullptr);
  esp_mqtt_client_start(mqtt);
}

void evenement(const char* fmt, ...) {
  char buf[200];
  va_list ap; va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  sortie(">>> %s\n", buf);
  envoyerMqtt(TOPIC_EVENT, buf, 1, 0);           // [NOUVEAU ROBOT] non bloquant
}

void publierCheminPrevu() {
  // points (cm) du chemin idéal à partir de la position actuelle
  char json[900];
  int k = snprintf(json, sizeof json, "{\"name\":\"%s\",\"pts\":[[%.1f,%.1f]", nomParcours.c_str(), posX / 10, posY / 10);
  float x = posX, y = posY, c = cap * RAD_TO_DEG;
  for (int i = 0; i < nPlan && k < (int)sizeof json - 40; i++) {
    if (plan[i].type == 'T') { c += plan[i].val; continue; }
    x += plan[i].val * cos(c * DEG_TO_RAD); y += plan[i].val * sin(c * DEG_TO_RAD);
    k += snprintf(json + k, sizeof json - k, ",[%.1f,%.1f]", x / 10, y / 10);
  }
  snprintf(json + k, sizeof json - k, "]}");
  envoyerMqtt(TOPIC_PATH, json, 1, 0);           // [NOUVEAU ROBOT] non bloquant
}

const char* nomMode() {
  switch (mode) { case MODE_MANUAL: return "manual"; case MODE_LINE: return "line"; case MODE_PATH: return "path"; case MODE_AUTO: return "auto"; default: return "stop"; }
}

void publierTelemetrie() {
  char json[1200];
  int n = snprintf(json, sizeof json,
    "{\"seq\":%lu,\"t\":%lu,\"mode\":\"%s\","
    "\"imu_ok\":%s,\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"gx\":%.2f,\"gy\":%.2f,\"gz\":%.2f,\"temp\":%.1f,"
    "\"line\":[%d,%d,%d],\"pos\":%d,\"lost\":%s,"
    "\"ml\":%d,\"mr\":%d,\"enc_l\":%ld,\"enc_r\":%ld,\"rpm_l\":%.1f,\"rpm_r\":%.1f,"
    "\"bat\":%.2f,\"bat_mv\":%.0f,\"rssi\":%d,"
    "\"x\":%.1f,\"y\":%.1f,\"th\":%.1f,\"th_enc\":%.1f,\"dist\":%.1f,"
    "\"path\":\"%s\",\"step\":%d,\"nsteps\":%d,\"step_txt\":\"%s\",\"cpr\":%.1f,"
    "\"imu_err\":%lu,\"cmd_ok\":%lu,\"cmd_rej\":%lu,",
    (unsigned long)++seq, (unsigned long)millis(), nomMode(),
    mpuOk ? "true" : "false", ax, ay, az, gx, gy, vitesseLacet(), tempC,
    ligne[0], ligne[1], ligne[2], lignePos, ligneLost ? "true" : "false",
    cmdG, cmdD, (long)encodeur(0), (long)encodeur(1), rpmG, rpmD,
    batV, batmV, (int)WiFi.RSSI(),
    posX / 10, posY / 10, degNorm(cap * RAD_TO_DEG), degNorm(capEnc * RAD_TO_DEG), distTot / 10,
    nomParcours.c_str(), etape + 1, nPlan, texteEtape, cfgCpr,
    (unsigned long)mpuErr, (unsigned long)cmdAccepted, (unsigned long)cmdRejected);
  // Bus CAN + gyrophare
  twai_status_info_t st = {};
  if (canOk) twai_get_status_info(&st);
  if (n > 0 && n < (int)sizeof json)
    snprintf(json + n, sizeof json - n,
      "\"can\":\"%s\",\"can_line\":%s,\"esp2\":%s,\"gyro_cmd\":\"%s\",\"gyro\":\"%s\",\"esp2_secu\":%s,"
      "\"can_tx_err\":%lu,\"can_rx_err\":%lu,\"can_rej\":%lu,\"esp2_rej\":%u,\"can_tx_fail\":%lu,"
      "\"ultra_ok\":%s,\"ultra\":[%u,%u,%u,%u,%u]}",
      !canOk ? "absent" : st.state == TWAI_STATE_BUS_OFF ? "bus_off" : esp2Ok() ? "ok" : "perdu",
      ligneCanOk() ? "true" : "false", esp2Ok() ? "true" : "false",
      nomCouleur(couleurVoulue()), esp2Ok() ? nomCouleur(couleurEsp2) : "inconnu",
      esp2Securite ? "true" : "false",
      (unsigned long)st.tx_error_counter, (unsigned long)st.rx_error_counter,
      (unsigned long)canRejets, esp2Rejets, (unsigned long)canEchecsEnvoi,
      ultraOk() ? "true" : "false", ultra[0], ultra[1], ultra[2], ultra[3], ultra[4]);
  envoyerMqtt(TOPIC_TELEMETRY, json, 0, 0);      // [NOUVEAU ROBOT] non bloquant
}

// ================================================================ réglages (#…)
void chargerReglages() {
  prefs.begin("robot", true);
  cfgSsid = prefs.getString("ssid", "");
  cfgPass = prefs.getString("pass", "");
  cfgBroker = prefs.getString("broker", "");
  cfgCpr = prefs.getFloat("cpr", 440.0f);
  cfgBatDiv = prefs.getFloat("batdiv", 1.0f);
  prefs.end();
  // [NOUVEAU ROBOT 30/11/2026] mesuré : 15,6 V au multimètre pour 1615 mV lus sur IO35 -> 9,66.
  // Un diviseur < 2 est impossible pour une 4S (non calibré) ; #bat permet toujours d'affiner.
  if (cfgBatDiv < 2.0f) cfgBatDiv = 9.66f;
}

void connecterWifi() {
  WiFi.mode(WIFI_STA);                        // initialise le Wi-Fi (nécessaire aussi pour le client MQTT)
  if (!BLUETOOTH_ACTIF) WiFi.setSleep(false); // [01/12] pas de mise en veille Wi-Fi (moins de retard, liaison plus solide)
  WiFi.disconnect();
  if (cfgSsid.length() == 0) return;
  WiFi.setAutoReconnect(true);
  WiFi.begin(cfgSsid.c_str(), cfgPass.c_str());
}

void info() {
  sortie("\n=== Robot CFM Lab : Wi-Fi + MQTT + parcours ===\n");
  sortie("MPU6050 : %s (adresse 0x%02X, WHO_AM_I 0x%02X, incline de %.1f deg -> compense) | encodeurs : %s | Bluetooth : \"%s\"\n",
         mpuOk ? "OK" : "ABSENT", mpuAddr, mpuId, inclinaisonDeg, encOk ? "OK" : "ERREUR",
         BLUETOOTH_ACTIF ? NOM_BLUETOOTH : "coupe (radio reservee au Wi-Fi)");
  sortie("Wi-Fi : \"%s\" (%s) %s %s | mot de passe : %s\n", cfgSsid.c_str(),
         cfgSsid.length() ? "configure" : "PAS CONFIGURE -> #ssid et #pass",
         WiFi.status() == WL_CONNECTED ? "CONNECTE, IP" : "non connecte",
         WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "",
         cfgPass.length() ? "enregistre" : "aucun");
  sortie("MQTT : %s (%s) | impulsions/tour : %.1f | diviseur batterie : %.3f\n",
         uriBroker().length() ? uriBroker().c_str() : "PAS CONFIGURE -> #broker <IP du PC>",
         mqttConnected ? "CONNECTE" : "non connecte", cfgCpr, cfgBatDiv);
  sortie("Bus CAN : %s (TX IO23, RX IO19, 500 kbit/s) | Arduino (0x021) : %s | capteurs de ligne : %s | gyrophare : %s%s\n",
         canOk ? "demarre" : "ERREUR", esp2Ok() ? "OK" : "absente", ligneCanOk() ? "recus" : "non recus",
         nomCouleur(couleurVoulue()), gyroForce >= 0 ? " (impose par #gyro)" : " (auto)");
  sortie("Commandes : s stop | e RAZ position | #info | #gyro auto|vert|blanc|rouge|off | {\"mode\":\"path\",\"name\":\"rect\",\"speed\":35}\n\n");
}

void reglage(String l) {
  l.trim();
  int sp = l.indexOf(' ');
  String cle = sp < 0 ? l : l.substring(0, sp);
  String val = sp < 0 ? "" : l.substring(sp + 1);
  val.trim();
  prefs.begin("robot", false);
  if (cle == "#ssid") { cfgSsid = val; prefs.putString("ssid", val); sortie("Wi-Fi : nom enregistre (\"%s\")\n", val.c_str()); prefs.end(); connecterWifi(); demarrerMqtt(); return; }
  if (cle == "#pass") { cfgPass = val; prefs.putString("pass", val); sortie("Wi-Fi : mot de passe enregistre (%u caracteres)\n", (unsigned)val.length()); prefs.end(); connecterWifi(); demarrerMqtt(); return; }
  if (cle == "#broker") { cfgBroker = val; prefs.putString("broker", val); prefs.end(); sortie("MQTT : broker = %s\n", uriBroker().c_str()); demarrerMqtt(); return; }
  if (cle == "#cpr") {
    float v = val.toFloat();
    if (v > 50 && v < 20000) { cfgCpr = v; prefs.putFloat("cpr", v); sortie("Impulsions par tour de roue = %.1f\n", v); }
    else sortie("Valeur invalide (exemple : #cpr 1980)\n");
    prefs.end(); return;
  }
  if (cle == "#bat") {
    float v = val.toFloat();
    if (v > 5 && v < 20 && batmV > 100) { cfgBatDiv = v / (batmV / 1000.0f); prefs.putFloat("batdiv", cfgBatDiv); sortie("Diviseur batterie = %.3f\n", cfgBatDiv); }
    else sortie("Exemple : #bat 12.1 (tension mesuree au multimetre, batterie branchee)\n");
    prefs.end(); return;
  }
  prefs.end();
  if (cle == "#info") { info(); return; }
  if (cle == "#gyro") {                            // test du gyrophare, sans moteurs
    if      (val == "auto")  gyroForce = -1;
    else if (val == "vert")  gyroForce = C_VERT;
    else if (val == "blanc") gyroForce = C_BLANC;
    else if (val == "rouge") gyroForce = C_ROUGE;
    else if (val == "off")   gyroForce = C_ETEINT;
    else { sortie("Exemple : #gyro vert (auto | vert | blanc | rouge | off)\n"); return; }
    sortie("Gyrophare : %s\n", gyroForce < 0 ? "automatique" : nomCouleur((uint8_t)gyroForce));
    return;
  }
  if (cle == "#reboot") { arreter("redemarrage"); delay(200); ESP.restart(); }
  sortie("Reglage inconnu : %s\n", cle.c_str());
}

// ================================================================ commandes
void commandeJson(const char* txt, Source src) {
  cJSON* root = cJSON_Parse(txt);
  if (!root) { cmdRejected++; sortie("[cmd] rejetee (JSON invalide)\n"); return; }
  cJSON* jm = cJSON_GetObjectItem(root, "mode");
  bool ok = cJSON_IsString(jm);
  if (ok && !strcmp(jm->valuestring, "stop")) arreter("commande stop");
  else if (ok && !strcmp(jm->valuestring, "manual")) {
    cJSON* jl = cJSON_GetObjectItem(root, "l"); cJSON* jr = cJSON_GetObjectItem(root, "r");
    ok = cJSON_IsNumber(jl) && cJSON_IsNumber(jr);
    if (ok) {
      if (mode == MODE_PATH) arreter("passage en manuel");
      manualL = constrain((int)jl->valuedouble, -100, 100); manualR = constrain((int)jr->valuedouble, -100, 100);
      mode = (manualL || manualR) ? MODE_MANUAL : MODE_STOP; sourceOrdre = src;
    }
  } else if (ok && !strcmp(jm->valuestring, "line")) {
    cJSON* js = cJSON_GetObjectItem(root, "speed");
    if (cJSON_IsNumber(js)) lineSpeed = constrain((int)js->valuedouble, 0, 100);
    if (mode == MODE_PATH) arreter("passage en suivi de ligne");
    lineLostSince = 0; mode = MODE_LINE; sourceOrdre = src;
  } else if (ok && !strcmp(jm->valuestring, "path")) {
    cJSON* jn = cJSON_GetObjectItem(root, "name"); cJSON* js = cJSON_GetObjectItem(root, "speed");
    lancerParcours(cJSON_IsString(jn) ? String(jn->valuestring) : String("rect"),
                   cJSON_IsNumber(js) ? (int)js->valuedouble : 30, src);
  } else if (ok && !strcmp(jm->valuestring, "reset_odom")) {
    if (mode == MODE_PATH) arreter("remise a zero");
    resetOdometrie(); evenement("position remise a zero");
  } else if (ok && !strcmp(jm->valuestring, "auto")) {
    cJSON* js = cJSON_GetObjectItem(root, "speed");
    autoSpeed = constrain(cJSON_IsNumber(js) ? (int)js->valuedouble : 30, 20, VITESSE_MAX);
    if (mode == MODE_PATH) arreter("passage en navigation auto");
    autoPhase = A_ROULE; autoBloqueT = 0; autoNbEsc = 0; autoEscFenetre = millis();
    autoEnLigne = false; autoNbPivots = 0;               // [NOUVEAU ROBOT] cap de référence repris au départ
    mode = MODE_AUTO; sourceOrdre = src;
    evenement("navigation auto demarree (%d %%, evitement ultrasons)", autoSpeed);
  } else ok = false;
  cJSON_Delete(root);
  if (ok) cmdAccepted++; else { cmdRejected++; sortie("[cmd] rejetee : %s\n", txt); }
}

void ligneRecue(char* l, Source src) {
  String s = String(l); s.trim();
  if (s.length() == 0) return;
  if (s == "s" || s == "stop") { arreter("commande s"); return; }
  if (s == "e") {                                  // robot immobile : compteurs, position et biais du gyro à zéro
    arreter("remise a zero");
    if (mpuOk) calibrerGyro(1000);
    pcnt_unit_clear_count(encUnit[0]); pcnt_unit_clear_count(encUnit[1]); resetOdometrie();
    evenement("encodeurs et position a zero (inclinaison du MPU %.1f deg, compensee)", inclinaisonDeg);
    return;
  }
  if (s == "h") { info(); return; }
  if (s[0] == '#') { reglage(s); return; }
  if (s[0] == '{') { commandeJson(s.c_str(), src); return; }
  sortie("Commande inconnue : %s (h = aide)\n", s.c_str());
}

void lireFlux(Stream& st, char* buf, uint8_t& n, Source src) {
  while (st.available()) {
    char c = st.read();
    if (c == '\n' || c == '\r') { if (n) { buf[n] = 0; ligneRecue(buf, src); n = 0; } }
    else if (n < 200) buf[n++] = c;
  }
}

// ================================================================ contrôle
// Navigation autonome « explorer et éviter » à partir des 5 ultrasons reçus par CAN.
// Si coincé : marche arrière, change de direction, puis reprend. Si vraiment bloqué : s'arrête.
// Pas de capteur à l'arrière -> la marche arrière reste courte.
// [NOUVEAU ROBOT 30/11/2026] Évitement par les côtés : sans les capteurs à 45° de l'ancien robot, seul un
// obstacle pile en face déclenchait une réaction ; maintenant les capteurs gauche / droite font s'écarter.
const int COTE_SEUIL = 20;    // cm : un côté plus proche -> le robot s'écarte en avançant (virage doux)
const int COTE_PROCHE = 10;   // cm : un côté plus proche -> pivot sur place vers l'autre côté
const int PIVOT_MIN = 28;     // % : en dessous (18 % avant), les pivots calaient au sol (test du 30/11)
// [30/11, 2e réglage] Déviation latérale ADOUCIE (l'utilisateur : « il tourne trop ») : plus de pivot sur place pour un
// obstacle de côté (~250°/s, le capteur n'est relu que toutes les ~0,15 s -> 30 à 50° de trop). On fait un ARC : une roue
// accélère et l'autre ralentit de ECART % (gauche = v + e, droite = v - e pour s'écarter à droite).
// [30/11, 3e réglage] Les arcs « une roue ralentie » tournaient encore 30 à 66° : le moteur DROIT est plus faible et cale
// dès qu'on le ralentit. La déviation est maintenant un ANGLE visé au gyroscope, par rapport à la direction de route
// (autoCapRef). Quand le côté est dégagé, le robot revient à sa direction de route : il longe l'obstacle.
// L'utilisateur veut une PETITE déviation (« qu'il s'éloigne un peu de l'obstacle au côté ») : angles faibles.
const float DEV_DOUX_MIN = 3;   // ° : obstacle de côté à COTE_SEUIL (20 cm)
const float DEV_DOUX_MAX = 8;   // ° : obstacle de côté à COTE_PROCHE (10 cm), proportionnel entre les deux
const float DEV_FORT = 12;      // ° : obstacle de côté sous COTE_PROCHE
const int DEV_CORR_MAX = 8;     // % : correction maximale entre les roues pendant une déviation (rotation douce)
// [30/11, accord de l'utilisateur] Pivots réglés en ANGLE (gyroscope) et non plus en durée : 0,9 s donnait ~90° sur
// l'ancien robot (3S) mais ~230° sur le nouveau (4S, 28 %).
const float PIVOT_DEVANT = 45;        // ° : obstacle devant (entre PROCHE et SEUIL) -> pivot vers le côté le plus libre
const float PIVOT_APRES_RECUL = 90;   // ° : après une marche arrière
const float PIVOT_TOL = 5;            // ° : tolérance d'arrivée
const int PIVOTS_MAX = 4;             // pivots « devant » d'affilée (180°) sans pouvoir rouler -> marche arrière
// [NOUVEAU ROBOT 30/11/2026] Maintien de cap au gyroscope pendant la phase « tout droit » : au test du 30/11, la
// roue gauche allait ~18 % plus vite et le robot dérivait à droite. Même correction que le mode parcours.
const float CAP_KP = 3.0f;    // % de différence entre les roues par degré d'écart
const int CAP_CORR_MAX = 15;  // % : correction maximale

void pasAuto() {
  if (!ultraOk()) { moteurs(0, 0); return; }         // pas de distances fraîches : on ne roule pas à l'aveugle
  auto eff = [](uint8_t x) -> int { return (x < 3) ? 255 : (int)x; };  // 0/parasite = rien en face
  int av = eff(ultra[0]), avg = eff(ultra[1]), avd = eff(ultra[2]), ga = eff(ultra[3]), dr = eff(ultra[4]);
  int front = av; if (avg < front) front = avg; if (avd < front) front = avd;
  uint32_t now = millis();
  const int SEUIL = 35, PROCHE = 18;                  // cm
  int v = autoSpeed;
  int t = (v * 7) / 10; if (t < PIVOT_MIN) t = PIVOT_MIN;   // vitesse de pivot
  static int etatCote = 0;                            // 0 rien, 1/2 écart doux, 3/4 pivot (pour le journal)
  bool enLigne = false;                               // mis à vrai seulement dans la branche « voie libre »

  auto coince = [&](const char* raison) {             // marche arrière, puis changement de direction
    autoPhase = A_RECULE; autoPhaseT = now; etatCote = 0;
    if (now - autoEscFenetre > 20000) { autoEscFenetre = now; autoNbEsc = 0; }
    autoNbEsc++;
    evenement("auto : coince (%s), marche arriere (%d)", raison, autoNbEsc);
    if (autoNbEsc >= 6) arreter("navigation auto : zone trop encombree");  // fin propre du test
  };
  // [NOUVEAU ROBOT] avancer à la vitesse v en visant le cap cible (rad), correction au gyroscope plafonnée à corrMax %
  auto suivreCap = [&](double cible, int corrMax) {
    float err = (cible - cap) * RAD_TO_DEG;                 // + = il faut tourner à gauche
    int corr = constrain((int)(CAP_KP * err), -corrMax, corrMax);
    moteurs(v - corr, v + corr);
  };
  auto noterCote = [&](int e, const char* txt, int d) {   // un événement seulement quand la réaction change
    if (e != etatCote) { etatCote = e; if (e) evenement("auto : %s (%d cm)", txt, d); }
  };

  switch (autoPhase) {
    case A_ROULE:
      if (front <= SEUIL) {                                    // obstacle devant
        etatCote = 0;
        if (front < PROCHE) coince("devant");                 // trop proche : marche arrière puis 90°
        else if (autoNbPivots >= PIVOTS_MAX) { autoNbPivots = 0; coince("pivots sans issue"); }
        else {                                                 // pivot de 45° vers le côté le plus dégagé
          autoSensTour = (ga + avg >= dr + avd) ? 1 : -1;      // +1 = gauche
          autoCapCible = cap + autoSensTour * PIVOT_DEVANT * DEG_TO_RAD;
          autoPhase = A_PIVOT; autoPhaseT = now; autoNbPivots++;
          evenement("auto : obstacle devant (%d cm), pivot de %d deg a %s", front, (int)PIVOT_DEVANT,
                    autoSensTour > 0 ? "gauche" : "droite");
        }
      } else if (ga < COTE_PROCHE && dr < COTE_PROCHE) {      // passage trop étroit des deux côtés
        coince("passage etroit");
      } else if (ga < COTE_PROCHE || dr < COTE_PROCHE) {      // un côté très proche : déviation franche (25°)
        bool versDroite = ga < dr;
        noterCote(versDroite ? 3 : 4, versDroite ? "obstacle tout pres a gauche, devie a droite"
                                                 : "obstacle tout pres a droite, devie a gauche", versDroite ? ga : dr);
        enLigne = true;
        if (!autoEnLigne) autoCapRef = cap;                    // pas encore de direction de route : la direction actuelle
        suivreCap(autoCapRef + (versDroite ? -DEV_FORT : DEV_FORT) * DEG_TO_RAD, DEV_CORR_MAX);   // + = gauche
        if (!autoBloqueT) autoBloqueT = now;
        if (now - autoBloqueT > 2500) coince("trop pres d'un cote");
      } else if (ga < COTE_SEUIL || dr < COTE_SEUIL) {        // un côté proche : déviation douce (5 à 15°)
        bool versDroite = ga < dr;
        int d = versDroite ? ga : dr;
        noterCote(versDroite ? 1 : 2, versDroite ? "obstacle a gauche, devie a droite"
                                                 : "obstacle a droite, devie a gauche", d);
        float dev = DEV_DOUX_MIN + (DEV_DOUX_MAX - DEV_DOUX_MIN) * (COTE_SEUIL - d) / (float)(COTE_SEUIL - COTE_PROCHE);
        enLigne = true;
        if (!autoEnLigne) autoCapRef = cap;
        suivreCap(autoCapRef + (versDroite ? -dev : dev) * DEG_TO_RAD, DEV_CORR_MAX);
        autoBloqueT = 0;
      } else {                                                 // voie libre : tout droit en gardant le cap
        noterCote(0, "", 0);
        enLigne = true;
        if (!autoEnLigne) autoCapRef = cap;                    // nouvelle ligne droite : garder la direction actuelle
        suivreCap(autoCapRef, CAP_CORR_MAX);                   // (après une déviation : revient à la direction de route)
        autoBloqueT = 0; autoNbPivots = 0;                     // il roule : la série de pivots est finie
      }
      break;
    case A_RECULE:                                    // marche arrière courte (pas de capteur arrière)
      moteurs(-v, -v);
      if (now - autoPhaseT > 700) {
        autoPhase = A_TOURNE; autoPhaseT = now; autoSensTour = (ga >= dr) ? 1 : -1;
        autoCapCible = cap + autoSensTour * PIVOT_APRES_RECUL * DEG_TO_RAD;   // [NOUVEAU ROBOT] 90° au gyroscope
      }
      break;
    case A_TOURNE:                                    // change de direction : 90° (après recul)
    case A_PIVOT: {                                   // ou 45° (obstacle devant), mesurés au gyroscope
      float err = (autoCapCible - cap) * RAD_TO_DEG;  // + = il reste à tourner à gauche
      if (fabsf(err) <= PIVOT_TOL || now - autoPhaseT > 2500) {   // arrivé (ou bloqué : on n'insiste pas)
        moteurs(0, 0); autoPhase = A_ROULE; autoBloqueT = 0;
      } else moteurs(err > 0 ? -t : t, err > 0 ? t : -t);
      break;
    }
  }
  autoEnLigne = enLigne;     // [NOUVEAU ROBOT] tout écart, pivot ou recul termine la ligne droite en cours
}

void pasControle() {
  // sécurité : robot qui bascule ou soulevé (accélération horizontale > 0,7 g pendant 0,2 s)
  static uint32_t basculeDepuis = 0;
  if (mode != MODE_STOP && mpuOk && (fabs(ax) > 0.7f || fabs(ay) > 0.7f || az < 0.3f)) {
    if (!basculeDepuis) basculeDepuis = millis();
    if (millis() - basculeDepuis > 200) { arreter("robot bascule ou souleve (MPU)"); basculeDepuis = 0; }
  } else basculeDepuis = 0;

  switch (mode) {
    case MODE_STOP: moteurs(0, 0); break;
    case MODE_MANUAL: moteurs(manualL, manualR); break;
    case MODE_LINE:
      if (ligneLost) {
        if (!lineLostSince) lineLostSince = millis();
        if (millis() - lineLostSince > 300) arreter("ligne perdue");
      } else {
        lineLostSince = 0;
        int corr = (int)(0.02f * lignePos);
        moteurs(lineSpeed + corr, lineSpeed - corr);
      }
      break;
    case MODE_PATH: pasParcours(); break;
    case MODE_AUTO: pasAuto(); break;
  }
}

// ================================================================ setup / loop
void setup() {
  initMoteurs();                                   // EN PREMIER : moteurs à l'arrêt
  Serial.begin(115200);
  delay(300);
  canOk = demarrerCan();                           // capteurs de ligne + gyrophare (carte ESP 2)
  analogSetPinAttenuation(PIN_BATTERIE, ADC_11db);
  Wire.begin(SDA_PIN, SCL_PIN, 100000);
  delay(100);
  initMpu();
  encOk = initEncodeur(0, ENC_G_A, ENC_G_B) && initEncodeur(1, ENC_D_A, ENC_D_B);
  chargerReglages();
  if (BLUETOOTH_ACTIF) SerialBT.begin(NOM_BLUETOOTH);
  pinMode(PIN_BOUTON_NAV, INPUT_PULLUP);       // [01/12] bouton noir (vers GND)
  pinMode(PIN_BUZZER, OUTPUT); digitalWrite(PIN_BUZZER, LOW);   // [02/12] buzzer IDS, muet au démarrage
  if (mpuOk) { delay(400); calibrerGyro(1500); }   // robot posé, immobile ; laisse le gyro se stabiliser avant
  resetOdometrie();
  connecterWifi();
  demarrerMqtt();
  info();
}

void loop() {
  static char bufUsb[201], bufBt[201];
  static uint8_t nUsb = 0, nBt = 0;
  static uint32_t tCtrl = 0, tTele = 0, tResume = 0;
  static bool mqttAvant = false;
  static int32_t rpmPrecG = 0, rpmPrecD = 0;
  uint32_t now = millis();

  // liaison Bluetooth
  bool c = BLUETOOTH_ACTIF && SerialBT.hasClient();
  if (c && !btClient) { btClient = true; info(); }
  else if (!c && btClient) { btClient = false; if (sourceOrdre == SRC_BT) arreter("Bluetooth perdu"); }

  // commandes
  lireFlux(Serial, bufUsb, nUsb, SRC_USB);
  if (BLUETOOTH_ACTIF) lireFlux(SerialBT, bufBt, nBt, SRC_BT);
  if (cmdPending) {
    char local[sizeof cmdBuf];
    portENTER_CRITICAL(&cmdMux); strcpy(local, cmdBuf); cmdPending = false; portEXIT_CRITICAL(&cmdMux);
    commandeJson(local, SRC_MQTT);
  }
  bool ordreDistant = sourceOrdre == SRC_MQTT || sourceOrdre == SRC_BOUTON;   // [01/12] bouton : même sécurité
  if (mqttAvant && !mqttConnected && ordreDistant) arreter("MQTT perdu");
  // [NOUVEAU ROBOT] battement de cœur : envoyé toutes les 0,5 s ; s'il ne revient plus, arrêt (même connecté en
  // apparence : la déconnexion « officielle » du client MQTT peut prendre plus de 10 s).
  static uint32_t tHb = 0; static uint32_t nHb = 0;
  if (mqttConnected && now - tHb >= HB_PERIODE_MS) { tHb = now; char hb[12]; snprintf(hb, sizeof hb, "%lu", (unsigned long)++nHb); envoyerMqtt(TOPIC_HB, hb, 0, 0); }
  if (ordreDistant && mode != MODE_STOP && !liaisonMqttOk()) arreter("MQTT perdu (le broker ne repond plus)");

  // [02/12/2026] buzzer : bipe pendant une alerte de l'IDS ; muet si l'IDS se tait (3 s) ou si MQTT est coupé
  {
    static bool alerteAvant = false;
    bool alerte = mqttConnected && idsAlerte && now - idsMs < IDS_SILENCE_MS;
    digitalWrite(PIN_BUZZER, (alerte && (now / 200) % 2 == 0) ? HIGH : LOW);
    if (alerte != alerteAvant) { alerteAvant = alerte; evenement(alerte ? "IDS : ALERTE, buzzer actif" : "IDS : fin d'alerte"); }
  }

  // [01/12] bouton noir : un appui franc (anti-rebond 50 ms) -> lance / arrête la navigation autonome
  {
    static bool etatStable = HIGH, dernierLu = HIGH;
    static uint32_t tChangement = 0;
    bool lu = digitalRead(PIN_BOUTON_NAV);
    if (lu != dernierLu) { dernierLu = lu; tChangement = now; }
    if (now - tChangement >= 50 && lu != etatStable) {
      etatStable = lu;
      if (etatStable == LOW) {                                   // appuyé
        if (mode != MODE_STOP) arreter("commande bouton noir");
        else if (!liaisonMqttOk()) sortie("Bouton noir : REFUSE, pas de connexion au PC (le dashboard doit pouvoir l'arreter)\n");
        else {
          char cmd[48];
          snprintf(cmd, sizeof cmd, "{\"mode\":\"auto\",\"speed\":%d}", VITESSE_BOUTON);
          evenement("bouton noir : navigation auto");
          commandeJson(cmd, SRC_BOUTON);
        }
      }
    }
  }
  if (mqttConnected && !mqttAvant) {
    // [01/12, diagnostic] durée depuis le démarrage + cause du dernier redémarrage : sur batterie, le robot se
    // connecte puis se tait -> plantage (uptime faible + cause) ou Wi-Fi faible (uptime qui grandit) ?
    const char* cause;
    switch (esp_reset_reason()) {
      case ESP_RST_POWERON: cause = "mise sous tension"; break;
      case ESP_RST_SW: cause = "redemarrage logiciel"; break;
      case ESP_RST_PANIC: cause = "PLANTAGE (panic)"; break;
      case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: cause = "PLANTAGE (watchdog)"; break;
      case ESP_RST_BROWNOUT: cause = "CHUTE DE TENSION (brownout)"; break;
      case ESP_RST_EXT: cause = "bouton EN"; break;
      default: cause = "autre"; break;
    }
    evenement("MQTT connecte (%s) | allume depuis %lu s | dernier redemarrage : %s | messages perdus : %lu",
              uriBroker().c_str(), (unsigned long)(millis() / 1000), cause, (unsigned long)mqttMsgPerdus);
  }
  mqttAvant = mqttConnected;

  // bus CAN : réception à chaque tour, ordre au gyrophare toutes les 100 ms
  static uint32_t tGyro = 0;
  if (canOk) {
    recevoirCan();
    if (now - tGyro >= 100) { tGyro = now; envoyerGyro(); envoyerOdo(); }
  }

  // capteurs + odométrie + contrôle à 100 Hz
  if (now - tCtrl >= 10) {
    float dt = (now - tCtrl) / 1000.0f;
    tCtrl = now;
    lireMpu();
    lireLigne();
    majOdometrie(dt > 0.05f ? 0.01f : dt);
    pasControle();
  }

  // télémétrie à 5 Hz ([01/12] était 10 Hz)
  if (now - tTele >= TELEMETRIE_MS) {
    float dtMin = (now - tTele) / 60000.0f;
    tTele = now;
    int32_t eg = encodeur(0), ed = encodeur(1);
    rpmG = (eg - rpmPrecG) / cfgCpr / dtMin; rpmD = (ed - rpmPrecD) / cfgCpr / dtMin;
    rpmPrecG = eg; rpmPrecD = ed;
    uint32_t s = 0; for (int i = 0; i < 4; i++) s += analogReadMilliVolts(PIN_BATTERIE);
    batmV = s / 4.0f; batV = batmV / 1000.0f * cfgBatDiv;
    publierTelemetrie();
  }

  // résumé lisible chaque seconde (USB + Bluetooth)
  if (now - tResume >= 1000) {
    tResume = now;
    sortie("mode=%s wifi=%s mqtt=%s | x=%.1f y=%.1f cm cap=%.0f | enc=%ld,%ld | ligne=%d%d%d%s | can=%s gyro=%s | az=%.2f | %s\n",
           nomMode(), WiFi.status() == WL_CONNECTED ? "ok" : "--", mqttConnected ? "ok" : "--",
           posX / 10, posY / 10, degNorm(cap * RAD_TO_DEG), (long)encodeur(0), (long)encodeur(1),
           ligne[0], ligne[1], ligne[2], ligneCanOk() ? "" : "(pas de CAN)",
           !canOk ? "ERREUR" : esp2Ok() ? "ok" : "perdu", esp2Ok() ? nomCouleur(couleurEsp2) : "?",
           az, texteEtape);
  }
}
