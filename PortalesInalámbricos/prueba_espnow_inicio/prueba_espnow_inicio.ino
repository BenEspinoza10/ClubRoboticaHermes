// =====================================================================
//  PRUEBA ESP-NOW  —  PORTAL INICIO  (la otra placa lleva prueba_espnow_meta)
//  Cada placa envía 10 pings por segundo y cuenta los que recibe del otro.
//  Cambia la configuración EN VIVO desde el Monitor Serie (115200, "Nueva línea"):
//     c6     -> canal 6            (1..13; ¡pon el mismo en las dos!)
//     p13    -> potencia 13 dBm    (2..20, admite decimales: p8.5)
//     a      -> alterna modo STA / AP (el portal META real usa AP)
//     r      -> pone los contadores a cero
//     s      -> empieza / detiene el envío de pings (arranca DETENIDO)
// =====================================================================
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <esp_arduino_version.h>
#include <esp_mac.h>

#define NOMBRE_PORTAL "INICIO"

// ---- MAC MANUAL ----------------------------------------------------
// true  = enviar directo a MAC_MANUAL (sin broadcast)
// false = buscar al otro por broadcast
// Escribe la MAC que muestra la OTRA placa al arrancar:
//   si la otra está en modo STA usa su "MAC STA"; si está en AP, su "MAC AP".
bool    usarMacManual = false;
uint8_t MAC_MANUAL[6] = {0x8C, 0x94, 0xDF, 0x6B, 0xAE, 0xA9};

// ---- Valores con los que arranca -----------------------------------

int   canal       = 1;
float potenciaDbm = 8.5;
bool  modoAP      = false;

#define MAGIC 0x50494E47UL   // "PING": ignora otros equipos ESP-NOW
typedef struct __attribute__((packed)) { uint32_t magic; uint32_t seq; uint8_t canal; } Ping;

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static uint8_t  macOtro[6];
static bool     otroConocido = false;
static volatile bool     otroNuevo = false;
static volatile uint32_t rx = 0, ackOk = 0, ackFallo = 0, errEnvio = 0, perdidos = 0, ultSeqOtro = 0;
static volatile uint8_t  canalOtro = 0;
static uint32_t seq = 0, rxAnt = 0;
static bool     activo = false;   // no envía nada hasta escribir 's'

#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 3, 0)
void alEnviar(const wifi_tx_info_t *, esp_now_send_status_t st) {
#else
void alEnviar(const uint8_t *, esp_now_send_status_t st) {
#endif
  if (!otroConocido) return;              // a broadcast no hay ACK: solo cuenta unicast
  if (st == ESP_NOW_SEND_SUCCESS) ackOk = ackOk + 1; else ackFallo = ackFallo + 1;
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void alRecibir(const esp_now_recv_info_t *info, const uint8_t *data, int len) { const uint8_t *mac = info->src_addr;
#else
void alRecibir(const uint8_t *mac, const uint8_t *data, int len) {
#endif
  if (len != sizeof(Ping)) return;
  Ping p; memcpy(&p, data, sizeof(p));
  if (p.magic != MAGIC) return;
  if (ultSeqOtro && p.seq > ultSeqOtro + 1) perdidos = perdidos + (p.seq - ultSeqOtro - 1);
  ultSeqOtro = p.seq;
  canalOtro = p.canal;
  rx = rx + 1;
  if (!otroConocido && !otroNuevo) { memcpy(macOtro, mac, 6); otroNuevo = true; }
}

void agregarPeer(const uint8_t *mac) {
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = canal;
  p.ifidx   = modoAP ? WIFI_IF_AP : WIFI_IF_STA;
  if (esp_now_is_peer_exist(mac)) esp_now_del_peer(mac);
  esp_err_t e = esp_now_add_peer(&p);
  if (e != ESP_OK) Serial.printf("¡esp_now_add_peer fallo! error %d\n", e);
}

void resetContadores() { rxAnt = 0; rx = ackOk = ackFallo = errEnvio = perdidos = ultSeqOtro = 0; }

void aplicar() {
  static bool iniciado = false;   // en el primer arranque no hay WiFi ni ESP-NOW que apagar
  if (iniciado) {
    esp_now_deinit();
    WiFi.mode(WIFI_OFF);
    delay(50);
  }
  iniciado = true;
  if (modoAP) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP("prueba-espnow", nullptr, canal);
  } else {
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(canal, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous(false);
  }
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_wifi_set_max_tx_power((int8_t)(potenciaDbm * 4));   // unidades de 0.25 dBm

  if (esp_now_init() != ESP_OK) { Serial.println("¡Error iniciando ESP-NOW!"); return; }
  esp_now_register_send_cb(alEnviar);
  esp_now_register_recv_cb(alRecibir);
  agregarPeer(BROADCAST);
  otroConocido = false; otroNuevo = false;
  if (usarMacManual) {
    memcpy(macOtro, MAC_MANUAL, 6);
    agregarPeer(macOtro);
    otroConocido = true;
  }
  resetContadores();

  uint8_t ch; wifi_second_chan_t sec; esp_wifi_get_channel(&ch, &sec);
  int8_t pot; esp_wifi_get_max_tx_power(&pot);
  Serial.printf("\n>>> Config: modo %s | canal %u | potencia %.2f dBm | MAC %s\n",
                modoAP ? "AP" : "STA", ch, pot / 4.0,
                modoAP ? WiFi.softAPmacAddress().c_str() : WiFi.macAddress().c_str());
}

void leerComando() {
  if (!Serial.available()) return;
  String s = Serial.readStringUntil('\n'); s.trim();
  if (s.length() == 0) return;
  char cmd = tolower(s[0]);
  if (cmd == 'c') {
    int v = s.substring(1).toInt();
    if (v < 1 || v > 13) { Serial.println("Canal fuera de rango (1..13)"); return; }
    canal = v;
  } else if (cmd == 'p') {
    float v = s.substring(1).toFloat();
    if (v < 2 || v > 20) { Serial.println("Potencia fuera de rango (2..20 dBm)"); return; }
    potenciaDbm = v;
  } else if (cmd == 'a') {
    modoAP = !modoAP;
  } else if (cmd == 's') {
    activo = !activo; resetContadores();
    Serial.println(activo ? "Envio INICIADO" : "Envio DETENIDO"); return;
  } else if (cmd == 'r') {
    resetContadores(); Serial.println("Contadores a cero"); return;
  } else {
    Serial.println("Comandos: s (iniciar/detener)  c<canal>  p<dBm>  a (STA/AP)  r (reset)"); return;
  }
  aplicar();
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== PRUEBA ESP-NOW - PORTAL " NOMBRE_PORTAL " === (escribe h para ayuda)");
  uint8_t m[6];
  esp_read_mac(m, ESP_MAC_WIFI_STA);
  Serial.printf("MAC STA: %02X:%02X:%02X:%02X:%02X:%02X\n", m[0], m[1], m[2], m[3], m[4], m[5]);
  esp_read_mac(m, ESP_MAC_WIFI_SOFTAP);
  Serial.printf("MAC AP : %02X:%02X:%02X:%02X:%02X:%02X\n", m[0], m[1], m[2], m[3], m[4], m[5]);
  aplicar();
  if (usarMacManual) Serial.printf("Destino MANUAL: %02X:%02X:%02X:%02X:%02X:%02X\n",
                                   macOtro[0], macOtro[1], macOtro[2], macOtro[3], macOtro[4], macOtro[5]);
  Serial.println("Escribe 's' para empezar a enviar pings.");
}

void loop() {
  static uint32_t tPing = 0, tInfo = 0;
  leerComando();

  if (otroNuevo) {               // se descubrió al otro: desde ahora unicast con ACK
    agregarPeer(macOtro);
    otroConocido = true; otroNuevo = false;
    Serial.printf("*** Otro portal encontrado: %02X:%02X:%02X:%02X:%02X:%02X ***\n",
                  macOtro[0], macOtro[1], macOtro[2], macOtro[3], macOtro[4], macOtro[5]);
  }

  if (!activo) return;

  if (millis() - tPing >= 100) {
    tPing = millis();
    Ping p = { MAGIC, ++seq, (uint8_t)canal };
    esp_err_t e = esp_now_send(otroConocido ? macOtro : BROADCAST, (uint8_t *)&p, sizeof(p));
    if (e != ESP_OK) errEnvio = errEnvio + 1;
  }

  if (millis() - tInfo >= 1000) {
    tInfo = millis();
    uint32_t r = rx;
    Serial.printf(NOMBRE_PORTAL " [%s c%d %.1fdBm] recibidos %2lu/s (esperado 10) | ACK ok %lu, fallo %lu | perdidos %lu | error envio %lu%s\n",
                  modoAP ? "AP" : "STA", canal, potenciaDbm, r - rxAnt, ackOk, ackFallo, perdidos, errEnvio,
                  otroConocido ? "" : "  <- aun no oye al otro");
    if (canalOtro && canalOtro != canal) Serial.printf("   ¡OJO! el otro dice estar en canal %u\n", canalOtro);
    rxAnt = r;
  }
}
