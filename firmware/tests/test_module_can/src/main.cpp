// =====================================================================
//  AUTO-TEST d'un module CAN SN65HVD230, tout seul (sans autre carte sur le bus)
//
//  Le contrôleur CAN de l'ESP32 (TWAI) est mis en mode « sans accusé de réception » (NO_ACK) et chaque trame est
//  envoyée avec la demande d'auto-réception : l'ESP émet par CTX, le module met le signal sur CANH/CANL, puis le
//  RELIT et le renvoie par CRX. L'ESP compare la trame relue à celle envoyée.
//   - module SAIN : chaque trame revient identique, 0 erreur ;
//   - module ABÎMÉ (émission) : l'ESP relit autre chose que ce qu'elle envoie -> erreurs de bit, rien ne revient.
//
//  Câblage : CTX -> D16, CRX -> D17, 3V3 -> 3V3, GND -> GND. CANH / CANL : NE RIEN BRANCHER (la résistance de
//  120 ohms du module suffit). ESP alimentée par son USB seulement.
//  100 trames (une toutes les 20 ms), puis le verdict. Touche « t » dans le moniteur : refaire le test.
// =====================================================================
#include <Arduino.h>
#include "driver/twai.h"

const gpio_num_t CAN_TX = GPIO_NUM_16;   // vers CTX du module
const gpio_num_t CAN_RX = GPIO_NUM_17;   // depuis CRX du module
const int NB_TRAMES = 100;

bool demarrer() {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX, CAN_RX, TWAI_MODE_NO_ACK);
  g.rx_queue_len = 20; g.tx_queue_len = 5;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) != ESP_OK) return false;
  return twai_start() == ESP_OK;
}

void arreter() { twai_stop(); twai_driver_uninstall(); }

void test() {
  Serial.println("\n=== AUTO-TEST du module CAN (500 kbit/s, mode sans ACK + auto-reception) ===");
  if (!demarrer()) { Serial.println("ERREUR : impossible de demarrer le controleur CAN"); return; }
  int envoyees = 0, bonnes = 0, fausses = 0, perdues = 0;
  for (int i = 0; i < NB_TRAMES; i++) {
    twai_message_t m = {};
    m.identifier = 0x123; m.data_length_code = 8; m.self = 1;           // auto-réception
    for (int k = 0; k < 8; k++) m.data[k] = (uint8_t)(i * 7 + k * 31);  // motif qui change à chaque trame
    if (twai_transmit(&m, pdMS_TO_TICKS(50)) == ESP_OK) envoyees++;
    twai_message_t r;
    if (twai_receive(&r, pdMS_TO_TICKS(50)) == ESP_OK) {
      bool ok = r.identifier == m.identifier && r.data_length_code == 8 && !memcmp(r.data, m.data, 8);
      if (ok) bonnes++; else fausses++;
    } else perdues++;
    delay(20);
  }
  twai_status_info_t st = {};
  twai_get_status_info(&st);
  Serial.printf("Trames envoyees : %d | relues IDENTIQUES : %d | relues FAUSSES : %d | jamais revenues : %d\n",
                envoyees, bonnes, fausses, perdues);
  Serial.printf("Etat du controleur : %s | erreurs d'emission %lu | erreurs de reception %lu | erreurs de bus %lu\n",
                st.state == TWAI_STATE_RUNNING ? "en marche" : st.state == TWAI_STATE_BUS_OFF ? "COUPE (bus-off)" :
                st.state == TWAI_STATE_RECOVERING ? "en reprise" : "arrete",
                (unsigned long)st.tx_error_counter, (unsigned long)st.rx_error_counter, (unsigned long)st.bus_error_count);
  if (bonnes == NB_TRAMES && st.bus_error_count == 0)
    Serial.println(">>> VERDICT : MODULE OK (emission et reception fonctionnent)");
  else if (bonnes == 0)
    Serial.println(">>> VERDICT : MODULE HS ou mal branche (rien ne revient correctement : verifier CTX->D16, CRX->D17, 3V3, GND)");
  else
    Serial.println(">>> VERDICT : MODULE DOUTEUX (une partie seulement des trames revient correctement)");
  arreter();
  Serial.println("(touche « t » pour refaire le test)");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  test();
}

void loop() {
  if (Serial.available() && Serial.read() == 't') test();
}
