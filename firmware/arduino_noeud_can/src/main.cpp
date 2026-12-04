// =====================================================================
//  Arduino Uno — nœud capteurs + gyrophare, sur bus CAN (MCP2515, 8 MHz, 500 kbit/s)
//  NOUVEAU ROBOT (30/11/2026) : 3 HC-SR04 (avant, gauche, droite) au lieu de 5.
//  Copie de arduino_capteurs_gyrophare ; changements marqués [NOUVEAU].
//  PFE Sécurité des systèmes embarqués — banc d'essai, données synthétiques.
//
//  Câblage :
//    MCP2515 : VCC->5V, GND->GND, CS->D10, SI->D11, SO->D12, SCK->D13, INT->rien
//    LED (220 ohms, patte longue=+, courte->GND) : rouge A5, verte D4, blanche D5
//    3 HC-SR04 (VCC->5V, GND->GND, ECHO en direct, SANS pont diviseur) :
//        avant        Trig D6  Echo A0
//        gauche       Trig D9  Echo A3
//        droite       Trig D2  Echo A4
//
//  Trames CAN :
//    0x080 GYRO_CMD  (recue du CFM) : [0] couleur 0 eteint/1 vert/2 blanc/3 rouge clign. [1] compteur [7] CRC8
//    0x021 ETAT      (emise, 100 ms): [0] couleur affichee [1] compteur recu [2] securite [3] rejets [7] CRC8
//    0x150 ULTRASON  (emise, 100 ms): [0] avant [1] 255 [2] 255 [3] gauche [4] droite (cm, 255=hors portee)
//                                     [5] compteur [7] CRC8 -> meme format qu'avant (45 deg absents = 255)
//    0x1F0 TEST_MPU  (recue du CFM, programme de test) : affichee dans le moniteur serie [NOUVEAU]
//  CRC8 SAE J1850 sur ID (2 octets) + octets 0..6.
//  Securite : sans GYRO_CMD valide depuis 300 ms -> rouge clignotant.
//
//  Moniteur serie 115200 : 't' = test LED, 'h' = aide + etat.
// =====================================================================
#include <SPI.h>
#include <mcp_can.h>

const byte PIN_CS = 10;
MCP_CAN CAN0(PIN_CS);

const byte LED_R = A5, LED_V = 4, LED_B = 5;   // rouge deplacee D3 -> A5 (D3 HS le 23/11/2026)
const byte NB_US = 3;                          // [NOUVEAU] 3 capteurs
const byte TRIG[NB_US] = {6, 9, 2};
const byte ECHO[NB_US] = {A0, A3, A4};
const char* NOM[NB_US] = {"avant", "gauche", "droite"};

const unsigned long ID_GYRO = 0x080, ID_ETAT = 0x021, ID_ULTRA = 0x150;
const unsigned long ID_TEST = 0x1F0;           // [NOUVEAU] etat du MPU envoye par le CFM (test)
unsigned long nbOrdres = 0, dernierTest = 0;   // [NOUVEAU] compteurs pour l'affichage
bool testMpuOk = false; int testGz10 = 0, testAz1000 = 0; byte testNbUltra = 0;
const byte ETEINT = 0, VERT = 1, BLANC = 2, ROUGE = 3;
const unsigned long DELAI_SECU = 300;   // ms sans ordre -> rouge clignotant

byte couleurDemandee = ROUGE, couleurAffichee = ROUGE, dernierCompteur = 0;
unsigned long dernierOrdre = 0;
bool ordreRecu = false, securite = true;
byte rejets = 0, compteurUltra = 0;
byte dist[NB_US] = {255, 255, 255};
byte hist[NB_US][3] = {{255,255,255},{255,255,255},{255,255,255}};
byte idxCapteur = 0;
const unsigned long INTERVAL_PING = 40;        // ms entre deux tirs : evite le cross-talk
bool canOk = false;

byte median3(byte a, byte b, byte c) {         // mediane de 3 : supprime les pics parasites
  if (a > b) { byte t = a; a = b; b = t; }
  if (b > c) { byte t = b; b = c; c = t; }
  if (a > b) { byte t = a; a = b; b = t; }
  return b;
}

// ---------- CRC8 SAE J1850 ----------
byte crc8(unsigned long id, const byte* d) {
  byte buf[9] = {(byte)(id & 0xFF), (byte)(id >> 8), d[0], d[1], d[2], d[3], d[4], d[5], d[6]};
  byte crc = 0xFF;
  for (byte k = 0; k < 9; k++) {
    crc ^= buf[k];
    for (byte i = 0; i < 8; i++) crc = (crc & 0x80) ? (byte)((crc << 1) ^ 0x1D) : (byte)(crc << 1);
  }
  return crc ^ 0xFF;
}

// ---------- LED ----------
void leds(bool r, bool v, bool b) { digitalWrite(LED_R, r); digitalWrite(LED_V, v); digitalWrite(LED_B, b); }

void afficher(byte c) {
  bool clign = (millis() / 250) % 2;
  if (c == VERT)       leds(false, true, false);              // arret
  else if (c == BLANC) leds(false, false, true);             // en mouvement
  else if (c == ROUGE) leds(clign, false, false);            // ALARME : rouge clignotant (rouge sur A5)
  else                 leds(false, false, false);
}

void testLeds() {
  Serial.println(F("Test LED : rouge, verte, blanche (1 s chacune)"));
  leds(true, false, false); delay(1000);
  leds(false, true, false); delay(1000);
  leds(false, false, true); delay(1000);
  leds(false, false, false);
}

// ---------- ultrasons ----------
byte mesure(byte i) {
  digitalWrite(TRIG[i], LOW);  delayMicroseconds(3);
  digitalWrite(TRIG[i], HIGH); delayMicroseconds(10);
  digitalWrite(TRIG[i], LOW);
  unsigned long us = pulseIn(ECHO[i], HIGH, 18000UL);   // ~3 m max
  if (us == 0) return 255;                               // pas d'echo
  unsigned long cm = us / 58UL;
  return cm > 254 ? 254 : (byte)cm;
}

// ---------- CAN ----------
void envoyer(unsigned long id, byte* d) {
  d[7] = crc8(id, d);
  CAN0.sendMsgBuf(id, 0, 8, d);
}

void recevoir() {
  while (CAN0.checkReceive() == CAN_MSGAVAIL) {
    unsigned long id; byte len; byte r[8];
    CAN0.readMsgBuf(&id, &len, r);
    if (id == ID_TEST && len == 8 && crc8(id, r) == r[7]) {   // [NOUVEAU] trame de test du CFM
      testMpuOk = r[0]; testGz10 = (int)(int16_t)(r[1] | (r[2] << 8));
      testAz1000 = (int)(int16_t)(r[3] | (r[4] << 8)); testNbUltra = r[5];
      dernierTest = millis();
      continue;
    }
    if (id != ID_GYRO || len != 8) continue;
    if (crc8(id, r) != r[7]) { if (rejets < 255) rejets++; continue; }
    if (r[0] > ROUGE)        { if (rejets < 255) rejets++; continue; }
    couleurDemandee = r[0];
    dernierCompteur = r[1];
    nbOrdres++;                                  // [NOUVEAU]
    dernierOrdre = millis();
    ordreRecu = true;
  }
}

const char* nomCouleur(byte c) {
  if (c == VERT) return "vert"; if (c == BLANC) return "blanc";
  if (c == ROUGE) return "rouge"; return "eteint";
}

bool initCan() {                               // tente l'init du MCP2515 ; vrai si reussi
  if (CAN0.begin(MCP_ANY, CAN_500KBPS, MCP_8MHZ) != CAN_OK) return false;
  CAN0.setMode(MCP_NORMAL);
  return true;
}

void etat() {
  Serial.print(F("dist(cm) "));
  for (byte i = 0; i < NB_US; i++) { Serial.print(NOM[i]); Serial.print('='); Serial.print(dist[i]); Serial.print(' '); }
  Serial.print(F("| gyro=")); Serial.print(nomCouleur(couleurAffichee));
  Serial.print(securite ? F(" (SECU)") : F(""));
  Serial.print(F(" | CAN=")); Serial.print(canOk ? F("ok") : F("ERREUR"));
  Serial.print(F(" rejets=")); Serial.print(rejets);
  Serial.print(F(" | ordres CFM=")); Serial.print(nbOrdres);   // [NOUVEAU]
  if (dernierTest && millis() - dernierTest < 1000) {
    Serial.print(F(" | CFM: MPU=")); Serial.print(testMpuOk ? F("OK") : F("ABSENT"));
    Serial.print(F(" gz=")); Serial.print(testGz10 / 10.0, 1);
    Serial.print(F(" az=")); Serial.print(testAz1000 / 1000.0, 2);
    Serial.print(F(" (0x150 recues par CFM: ")); Serial.print(testNbUltra); Serial.print(')');
  } else Serial.print(F(" | CFM: aucune trame de test"));
  Serial.println();
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_R, OUTPUT); pinMode(LED_V, OUTPUT); pinMode(LED_B, OUTPUT);
  for (byte i = 0; i < NB_US; i++) { pinMode(TRIG[i], OUTPUT); pinMode(ECHO[i], INPUT); digitalWrite(TRIG[i], LOW); }
  Serial.println(F("\n=== Arduino : 3 capteurs + gyrophare (CAN 500 kbit/s) ==="));
  testLeds();
  canOk = initCan();
  Serial.println(canOk ? F("MCP2515 : OK") : F("MCP2515 : pas encore pret, reessai automatique..."));
  Serial.println(F("t = test LED | h = etat"));
}

void loop() {
  static unsigned long tEtat = 0, tUltra = 0, tAff = 0;
  unsigned long now = millis();

  if (Serial.available()) { char c = Serial.read(); if (c == 't') testLeds(); else if (c == 'h') etat(); }

  // auto-récupération : si le CAN n'est pas pret, on réessaie tout seul (plus besoin de power-cycle)
  static unsigned long tCan = 0;
  if (!canOk && now - tCan >= 1000) {
    tCan = now;
    canOk = initCan();
    if (canOk) Serial.println(F("MCP2515 : OK (init reussie)"));
  }

  if (canOk) recevoir();

  // mesure d'un capteur toutes les INTERVAL_PING ms (anti cross-talk) + filtre median
  static unsigned long tPing = 0;
  if (now - tPing >= INTERVAL_PING) {
    tPing = now;
    byte v = mesure(idxCapteur);
    hist[idxCapteur][2] = hist[idxCapteur][1];
    hist[idxCapteur][1] = hist[idxCapteur][0];
    hist[idxCapteur][0] = v;
    dist[idxCapteur] = median3(hist[idxCapteur][0], hist[idxCapteur][1], hist[idxCapteur][2]);
    idxCapteur = (idxCapteur + 1) % NB_US;
  }

  // securite + affichage gyrophare
  securite = !ordreRecu || (now - dernierOrdre > DELAI_SECU);
  couleurAffichee = securite ? ROUGE : couleurDemandee;
  afficher(couleurAffichee);

  if (canOk && now - tEtat >= 100) {
    tEtat = now;
    byte d[8] = {couleurAffichee, dernierCompteur, (byte)(securite ? 1 : 0), rejets, 0, 0, 0, 0};
    envoyer(ID_ETAT, d);
  }
  if (canOk && now - tUltra >= 100) {
    tUltra = now;
    byte d[8] = {dist[0], 255, 255, dist[1], dist[2], compteurUltra++, 0, 0};   // [NOUVEAU] meme format
    envoyer(ID_ULTRA, d);
  }
  if (now - tAff >= 1000) { tAff = now; etat(); }
}
