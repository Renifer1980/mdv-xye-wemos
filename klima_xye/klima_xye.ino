// v5.1 (2026-11-26): MAX485 przeniesiony z D7/D8 (Serial.swap) na RX/TX - bez rezystora na D8. Reszta jak v5.
// *****************************************************************
// Wemos D1 mini + MAX485 -> Midea/MDV XYE (CN3)  -  ETAP 2: odczyt + STEROWANIE
// v5 (26.11.2026): v4 + komenda SET 0xC3 (tryb, wentylator, nastawa)
//
// ZMIANY v5 wzgledem v4 (wszystko z v4 zachowane, polling bez zmian):
//  * Zapamietany ostatni poprawny stan z odpowiedzi 0xC0 (tryb, wentylator,
//    nastawa). Kazda komenda set wysyla PELNY stan ze zmienionym jednym polem.
//    Jesli stan jest starszy niz 15 s (np. poll_off), przed set robione jest
//    swieze query; gdy sie nie uda - set jest odrzucony (nic nie idzie na linie).
//  * Komendy na ESP_10_inCommand:
//      mode off|cool|heat|dry|fan_only|auto
//      temp N            (16..30, spoza zakresu = odrzucone)
//      fan auto|high|medium|low
//      setraw <16 bajtow hex>   (reczne testy; CRC na [14] liczone automatycznie;
//                                wymagane AA na [0] i 55 na [15])
//  * Tematy pod encje climate w HA (subskrybowane w reconnect, payload jak wyzej):
//      ESP_10_klima/set/mode   ESP_10_klima/set/temp   ESP_10_klima/set/fan
//    UWAGA: nie publikowac ich z retain=true (po reconnect Wemos wykonalby set).
//  * Po wyslaniu set: log TX i calej odpowiedzi do debug (jak w query),
//    publikacja ESP_10_klima/xye/set_raw ("TX ... | RX ..."), po ~500 ms
//    automatyczne query odswiezajace stan.
//  * Zadnego set przy starcie. Set wysylany WYLACZNIE na komende MQTT.
//
// Ramka SET 0xC3 (16 B), NIEZWERYFIKOWANA na tej jednostce (zrodla: codeberg
// xye/xye, HomeOps/ESPHome-Midea-XYE, Bunicutz/ESP32_Midea_RS485):
//   [0]=AA [1]=C3 [2]=adres [3]=00 [4]=80 [5]=00
//   [6]=tryb (00 off, 80 auto, 81 fan, 82 dry, 84 heat, 88 cool)
//   [7]=wentylator (80 auto, 01 high, 02 medium, 04 low)
//   [8]=nastawa w st. C   [9]=timer start=00  [10]=timer stop=00
//   [11]=flagi trybu=00   [12]=00   [13]=FF-C3=3C   [14]=CRC   [15]=55
//   CRC = 0xFF - (suma wszystkich bajtow poza [14], z AA i 55)
//   Przyklad cool, low, 23 C, adres 0: AA C3 00 00 80 00 88 04 17 00 00 00 00 3C DE 55
//
// Struktura WiFi / OTA / MQTT wg sprawdzonego szkicu Marka (BME280)
// *****************************************************************
// Polaczenia:
//   MAX485 VCC -> 3V3 (NIE 5 V - RO dalby 5 V na RX!), GND -> G
//   MAX485 RO -> RX (GPIO3), DI -> TX (GPIO1)   [v5.1, bez swap]
//   MAX485 RE + DE zwarte razem -> D1 (GPIO5): LOW = odbior, HIGH = nadawanie
//   UWAGA: RX/TX dzielone z USB/CH340 - przy wgrywaniu po USB odlacz RO/DI; OTA bez zmian
//   MAX485 A -> X, B -> Y, GND -> E  (CN3 XYE na plycie klimy)
//   D8 wolny - problem startu (GPIO15) znika
// Diagnostyka przez MQTT: temat ESP_10_klima/debug
//   komendy na ESP_10_inCommand: query, sniff [s], info, addr N, poll_on, poll_off, reset,
//                                mode X, temp N, fan X, setraw HEX
// UWAGA: UART0 (Serial) pracuje z klima 4800 8N1, wiec:
//   - debug idzie na Serial1 (tylko TX, GPIO2 = D4, 115200) - dioda LED
//     na D4 bedzie migac przy logach, dlatego nie sterujemy nia recznie,
//   - wgrywanie przez USB: najpierw odlacz RO od RX (OTA dziala normalnie)
// *****************************************************************

#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <WiFiUdp.h>
#include <ArduinoOTA.h>
#include <PubSubClient.h>
// Wifi Setup and other secrets
#include "secrets.h"

// WiFi details:
const char* ssid = WIFI_SSID;
const char* password = WIFI_PASSWD;
const char* devname = "ESP-10-ota-XY485";
// MQTT server details:
const char* mqtt_server = MQTT_HOST;
short unsigned int mqtt_port = MQTT_PORT;
// MQTT client details
const char* clientID = "ESP_10_klima";
const char* userID = MQTT_USER_ID;
const char* userPWD = MQTT_USER_PWD;
// MQTT topics
const char* inTopic              = "ESP_10_inCommand";
const char* signalstrength_topic = "ESP_10_klima/signalstrength";
const char* status_topic         = "ESP_10_klima/status";      // online / offline (LWT)
const char* raw_topic            = "ESP_10_klima/xye/raw";     // surowa odpowiedz HEX
const char* err_topic            = "ESP_10_klima/xye/error";   // timeout / crc / dlugosc
const char* set_raw_topic        = "ESP_10_klima/xye/set_raw"; // ostatni set: TX + RX (HEX)
const char* debug_topic          = "ESP_10_klima/debug";       // diagnostyka (zamiast monitora portu)
const char* mode_topic           = "ESP_10_klima/mode";
const char* fan_topic            = "ESP_10_klima/fan";
const char* setpoint_topic       = "ESP_10_klima/setpoint";
const char* t1_topic             = "ESP_10_klima/temp_room";   // T1 - powietrze w pomieszczeniu
const char* t2a_topic            = "ESP_10_klima/temp_t2a";    // T2A - wymiennik wejscie
const char* t2b_topic            = "ESP_10_klima/temp_t2b";    // T2B - wymiennik wyjscie
const char* t3_topic             = "ESP_10_klima/temp_t3";     // T3 - jednostka zewn.
// Tematy komend dla encji climate w HA (payload jak w komendach tekstowych)
const char* set_mode_topic       = "ESP_10_klima/set/mode";    // off|cool|heat|dry|fan_only|auto
const char* set_temp_topic       = "ESP_10_klima/set/temp";    // 16..30
const char* set_fan_topic        = "ESP_10_klima/set/fan";     // auto|high|medium|low

// Debug na Serial1 (GPIO2 / D4)
#define DBG Serial1
#define DBG_BAUD 115200
#define XYE_BAUD 4800
#define XYE_DE   5            // D1 (GPIO5) -> RE+DE MAX485

// XYE
#define XYE_REQ_LEN  16
#define XYE_RESP_LEN 32
#define XYE_TIMEOUT  500      // ms na odpowiedz
uint8_t xyeAddr = 0x00;       // adres jednostki (domyslnie 0)

// Zakres nastawy przyjmowany przez komende 'temp'
#define SET_TEMP_MIN 16
#define SET_TEMP_MAX 30
// Po set: query odswiezajace stan po tylu ms
#define SET_REFRESH_MS 500
// Stan starszy niz to -> przed set swieze query
#define STATE_MAX_AGE_MS 15000UL

// Initial variables
const unsigned long watchdog = 60000;   // RSSI co 60 s
const unsigned long pollEvery = 10000;  // odpytanie klimy co 10 s
bool pollingOn = true;
unsigned long previousMillis = 0;
unsigned long previousPoll = 0;

uint8_t resp[XYE_RESP_LEN];

// Ostatni poprawny stan z 0xC0 (podstawa pelnej ramki set)
struct XyeState {
  bool valid;
  uint8_t mode;       // surowy bajt [8]: 00 / 80 / 81 / 82 / 84 / 88
  uint8_t fan;        // znormalizowany: 80 auto, 01 high, 02 medium, 04 low
  uint8_t setpoint;   // st. C
  unsigned long ms;   // millis() ostatniej aktualizacji (odczyt lub set)
};
XyeState st = { false, 0x00, 0x80, 24, 0 };

bool pendingQuery = false;              // query odswiezajace po set
unsigned long pendingQueryAt = 0;

WiFiClient espClient;
PubSubClient client(espClient);

// ************************** XYE helpers **************************
String toHex(const uint8_t* b, int n) {
  String s; char t[4];
  for (int i = 0; i < n; i++) { sprintf(t, "%02X ", b[i]); s += t; }
  s.trim();
  return s;
}

// Log jednoczesnie na Serial1 i do MQTT (ESP_10_klima/debug)
void dbg(const String& m) {
  DBG.println(m);
  if (client.connected()) client.publish(debug_topic, m.c_str());
}

// CRC XYE: 0xFF - (suma wszystkich bajtow ramki poza bajtem CRC) & 0xFF
uint8_t xyeCrc(const uint8_t* b, int len, int crcPos) {
  uint8_t sum = 0;
  for (int i = 0; i < len; i++) if (i != crcPos) sum += b[i];
  return 0xFF - sum;
}

// Temperatura: (raw - 0x28) / 2  [st. C]  - do weryfikacji na Twojej jednostce
float xyeTemp(uint8_t raw) { return ((int)raw - 0x28) / 2.0; }

const char* modeName(uint8_t m) {
  switch (m) {
    case 0x00: return "off";
    case 0x80: return "auto";
    case 0x88: return "cool";
    case 0x82: return "dry";
    case 0x84: return "heat";
    case 0x81: return "fan_only";
    default:   return "unknown";
  }
}
const char* fanName(uint8_t f) {
  switch (f & 0x87) {
    case 0x80: return "auto";
    case 0x01: return "high";
    case 0x02: return "medium";
    case 0x04: return "low";
    default:   return "unknown";
  }
}

// Bajt trybu dozwolony w ramce set
bool modeValid(uint8_t m) {
  return m == 0x00 || m == 0x80 || m == 0x81 || m == 0x82 || m == 0x84 || m == 0x88;
}

// Bajt wentylatora z odpowiedzi -> wartosc do ramki set (80 auto, 01, 02, 04)
uint8_t fanNormalize(uint8_t f) {
  if (f & 0x80) return 0x80;
  switch (f & 0x07) {
    case 0x01: return 0x01;
    case 0x02: return 0x02;
    case 0x03:
    case 0x04: return 0x04;
    default:   return 0x80;
  }
}

// Wysyla 16 B na magistrale (DE HIGH ... DE LOW) i zbiera WSZYSTKIE bajty w oknie
// odpowiedzi. Zwraca liczbe odebranych bajtow.
int xyeExchange(const uint8_t* req, uint8_t* all, int allMax) {
  int junk = 0;
  while (Serial.available()) { Serial.read(); junk++; }   // wyczysc smieci
  if (junk) dbg("XYE: przed TX w buforze bylo " + String(junk) + " B");

  digitalWrite(XYE_DE, HIGH);                 // MAX485: nadawanie
  delay(5);                                   // linia w spoczynku przed 0xAA
  Serial.write(req, XYE_REQ_LEN);
  Serial.flush();                             // czekaj az ostatni bit wyjdzie z UART
  delayMicroseconds(2100);                    // ~1 bajt przy 4800: flush() na ESP8266 nie czeka na rejestr przesuwny
  digitalWrite(XYE_DE, LOW);                  // MAX485: odbior

  int total = 0;
  unsigned long t0 = millis();
  while (millis() - t0 < XYE_TIMEOUT && total < allMax) {
    if (Serial.available()) all[total++] = Serial.read();
    yield();
  }
  return total;
}

// Szuka 0xAA w all[] i kopiuje od niego do resp[]. Zwraca dlugosc (0 = brak AA).
int xyeExtractFrame(const uint8_t* all, int total) {
  int n = 0, start = -1;
  for (int i = 0; i < total; i++) if (all[i] == 0xAA) { start = i; break; }
  if (start >= 0) for (int i = start; i < total && n < XYE_RESP_LEN; i++) resp[n++] = all[i];
  return n;
}

// Zapytanie o stan (0xC0). Dla adresu 0 daje znana ramke:
// AA C0 00 00 80 00 00 00 00 00 00 00 00 3F 81 55
void xyeQuery() {
  uint8_t req[XYE_REQ_LEN] = {0};
  req[0]  = 0xAA;          // preambula
  req[1]  = 0xC0;          // komenda: query
  req[2]  = xyeAddr;       // adres jednostki
  req[3]  = 0x00;          // nasz adres (master)
  req[4]  = 0x80;          // ramka od mastera
  req[5]  = 0x00;          // nasz adres
  req[13] = 0xFF - req[1]; // kontrola komendy
  req[15] = 0x55;          // zakonczenie
  req[14] = xyeCrc(req, XYE_REQ_LEN, 14);

  uint8_t all[64];
  // TX logujemy po wyslaniu (jak w v4), wiec najpierw wymiana, potem log
  int total = xyeExchange(req, all, sizeof(all));
  dbg("XYE TX addr=" + String(xyeAddr) + ": " + toHex(req, XYE_REQ_LEN));
  dbg("XYE RX wszystkie bajty: " + String(total) + (total ? String(String(" -> ") + toHex(all, total)) : String("")));

  int n = xyeExtractFrame(all, total);

  if (total == 0) {
    dbg("XYE: brak jakichkolwiek bajtow (timeout)");
    client.publish(err_topic, "timeout");
    return;
  }
  if (n == 0) {
    client.publish(err_topic, "no_AA");       // cos przyszlo, ale bez poczatku ramki
    return;
  }
  String hex = toHex(resp, n);
  client.publish(raw_topic, hex.c_str());
  DBG.print("XYE RX ("); DBG.print(n); DBG.print("): "); DBG.println(hex);

  if (n != XYE_RESP_LEN) { client.publish(err_topic, "short_frame"); return; }
  if (resp[31] != 0x55)  { client.publish(err_topic, "bad_end");     return; }
  if (xyeCrc(resp, XYE_RESP_LEN, 30) != resp[30]) {
    client.publish(err_topic, "crc");       // ramka i tak jest w raw - sprawdzimy recznie
    dbg("XYE: zly CRC, policzony " + String(xyeCrc(resp, XYE_RESP_LEN, 30), HEX) + ", w ramce " + String(resp[30], HEX));
    return;
  }

  // Mapowanie pol (zweryfikowane z pilotem na tej jednostce: [8] tryb, [9] wentylator, [10] nastawa)
  client.publish(mode_topic,     modeName(resp[8]), true);
  client.publish(fan_topic,      fanName(resp[9]),  true);
  client.publish(setpoint_topic, String(resp[10]).c_str(), true);
  client.publish(t1_topic,  String(xyeTemp(resp[11]), 1).c_str(), true);
  client.publish(t2a_topic, String(xyeTemp(resp[12]), 1).c_str(), true);
  client.publish(t2b_topic, String(xyeTemp(resp[13]), 1).c_str(), true);
  client.publish(t3_topic,  String(xyeTemp(resp[14]), 1).c_str(), true);

  // v5: zapamietaj stan jako podstawe ramki set (tylko z poprawnej odpowiedzi 0xC0)
  if (resp[1] == 0xC0) {
    st.mode = resp[8];
    st.fan = fanNormalize(resp[9]);
    uint8_t sp = resp[10] & 0xBF;          // bit 6 bywa flaga statusu, nie temperatury
    st.setpoint = (sp >= SET_TEMP_MIN && sp <= SET_TEMP_MAX) ? sp : 24;
    st.valid = true;
    st.ms = millis();
  }
}

// ************************** XYE set (0xC3) **************************
// Buduje 16-bajtowa ramke SET. Timery, flagi trybu i bajt [12] = 0.
void xyeBuildSet(uint8_t* f, uint8_t mode, uint8_t fan, uint8_t temp) {
  memset(f, 0, XYE_REQ_LEN);
  f[0]  = 0xAA;            // preambula
  f[1]  = 0xC3;            // komenda: set
  f[2]  = xyeAddr;         // adres jednostki
  f[3]  = 0x00;            // nasz adres (master)
  f[4]  = 0x80;            // ramka od mastera
  f[5]  = 0x00;            // nasz adres
  f[6]  = mode;            // tryb
  f[7]  = fan;             // wentylator
  f[8]  = temp;            // nastawa w st. C
  // [9] timer start, [10] timer stop, [11] flagi trybu, [12] = 0
  f[13] = 0xFF - f[1];     // kontrola komendy = 0x3C
  f[15] = 0x55;            // zakonczenie
  f[14] = xyeCrc(f, XYE_REQ_LEN, 14);
}

// Wysyla gotowa ramke 16 B (set albo setraw), loguje TX i cala odpowiedz,
// publikuje xye/set_raw i planuje query za ~500 ms.
void xyeSendFrame(const uint8_t* f, const char* why) {
  uint8_t all[64];
  int total = xyeExchange(f, all, sizeof(all));
  String txHex = toHex(f, XYE_REQ_LEN);
  dbg(String("XYE SET TX (") + why + ") addr=" + String(xyeAddr) + ": " + txHex);
  dbg("XYE SET RX wszystkie bajty: " + String(total) + (total ? String(String(" -> ") + toHex(all, total)) : String("")));

  int n = xyeExtractFrame(all, total);
  String rxHex = n ? toHex(resp, n) : String("-");
  client.publish(set_raw_topic, (String("TX ") + txHex + " | RX " + rxHex).c_str());

  if (total == 0) {
    dbg("XYE SET: brak odpowiedzi (timeout)");
    client.publish(err_topic, "set_timeout");
  } else if (n == 0) {
    client.publish(err_topic, "set_no_AA");
  } else if (n != XYE_RESP_LEN || resp[31] != 0x55 || xyeCrc(resp, XYE_RESP_LEN, 30) != resp[30]) {
    dbg("XYE SET: odpowiedz niepoprawna (dl=" + String(n) + ")");
    client.publish(err_topic, "set_bad_response");
  } else {
    dbg("XYE SET: odpowiedz 32 B, CRC OK, cmd=" + String(resp[1], HEX));
  }

  pendingQuery = true;                         // odswiez stan po ~500 ms
  pendingQueryAt = millis() + SET_REFRESH_MS;
}

void setReject(const String& why) {
  dbg("SET odrzucony: " + why);
  client.publish(err_topic, ("set_rejected: " + why).c_str());
}

// Gwarantuje swiezy stan (query jesli starszy niz STATE_MAX_AGE_MS)
bool ensureState() {
  if (!st.valid || millis() - st.ms > STATE_MAX_AGE_MS) xyeQuery();
  return st.valid && (millis() - st.ms <= STATE_MAX_AGE_MS);
}

// Pelny stan ze zmienionym polem: -1 = bez zmiany
void xyeSetState(int newMode, int newFan, int newTemp, const char* why) {
  if (!ensureState()) { setReject("brak swiezego stanu z 0xC0 (nie wysylam set)"); return; }
  uint8_t mode = newMode >= 0 ? (uint8_t)newMode : st.mode;
  uint8_t fan  = newFan  >= 0 ? (uint8_t)newFan  : st.fan;
  uint8_t temp = newTemp >= 0 ? (uint8_t)newTemp : st.setpoint;
  if (!modeValid(mode)) { setReject("nieznany tryb w stanie: " + String(mode, HEX)); return; }

  uint8_t f[XYE_REQ_LEN];
  xyeBuildSet(f, mode, fan, temp);
  xyeSendFrame(f, why);

  // Stan optymistycznie, zeby kolejne set (np. mode + temp z HA) skladaly sie poprawnie;
  // query po ~500 ms i tak go nadpisze faktycznym.
  st.mode = mode; st.fan = fan; st.setpoint = temp; st.ms = millis();
}

// ************************** komendy set (tekst) **************************
int parseModeArg(const String& s) {
  if (s == "off")  return 0x00;
  if (s == "cool") return 0x88;
  if (s == "heat") return 0x84;
  if (s == "dry")  return 0x82;
  if (s == "fan_only" || s == "fan") return 0x81;
  if (s == "auto") return 0x80;
  return -1;
}
int parseFanArg(const String& s) {
  if (s == "auto")   return 0x80;
  if (s == "high")   return 0x01;
  if (s == "medium") return 0x02;
  if (s == "low")    return 0x04;
  return -1;
}
// Liczba calkowita 16..30 (przyjmuje tez "23.0"); inaczej -1
int parseTempArg(const String& s) {
  if (s.length() == 0) return -1;
  char* end = nullptr;
  float v = strtof(s.c_str(), &end);
  if (end == s.c_str() || *end != '\0') return -1;
  if (v != v) return -1;                                  // NaN
  if (v < SET_TEMP_MIN - 0.01f || v > SET_TEMP_MAX + 0.01f) return -1;
  int t = (int)(v + 0.5f);
  if (t < SET_TEMP_MIN || t > SET_TEMP_MAX) return -1;
  return t;
}

void cmdMode(const String& arg) {
  int m = parseModeArg(arg);
  if (m < 0) { setReject("mode '" + arg + "' (dozwolone: off cool heat dry fan_only auto)"); return; }
  xyeSetState(m, -1, -1, "mode");
}
void cmdTemp(const String& arg) {
  int t = parseTempArg(arg);
  if (t < 0) { setReject("temp '" + arg + "' (dozwolone " + String(SET_TEMP_MIN) + ".." + String(SET_TEMP_MAX) + ")"); return; }
  xyeSetState(-1, -1, t, "temp");
}
void cmdFan(const String& arg) {
  int f = parseFanArg(arg);
  if (f < 0) { setReject("fan '" + arg + "' (dozwolone: auto high medium low)"); return; }
  xyeSetState(-1, f, -1, "fan");
}

// "AA C3 00 ..." / "aac3..." / "AA:C3:..." -> dokladnie 16 bajtow
bool parseHex16(const String& s, uint8_t* out) {
  int n = 0, hi = -1;
  for (unsigned int i = 0; i < s.length(); i++) {
    char c = s[i];
    int v = -1;
    if (c >= '0' && c <= '9') v = c - '0';
    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
    if (v >= 0) {
      if (hi < 0) hi = v;
      else { if (n >= XYE_REQ_LEN) return false; out[n++] = (uint8_t)(hi * 16 + v); hi = -1; }
    } else if (c == ' ' || c == ':' || c == '-' || c == ',') {
      if (hi >= 0) return false;            // separator w srodku bajtu
    } else {
      return false;
    }
  }
  return n == XYE_REQ_LEN && hi < 0;
}

void cmdSetRaw(const String& arg) {
  uint8_t f[XYE_REQ_LEN];
  if (!parseHex16(arg, f)) { setReject("setraw wymaga dokladnie 16 bajtow HEX"); return; }
  if (f[0] != 0xAA || f[15] != 0x55) { setReject("setraw: [0] musi byc AA, [15] musi byc 55"); return; }
  f[14] = xyeCrc(f, XYE_REQ_LEN, 14);       // CRC zawsze przeliczane
  xyeSendFrame(f, "setraw");                // stan nie jest zmieniany - zrobi to query
}

// ************************** MQTT callback **************************
void callback(char* topicIn, byte* payload, unsigned int length) {
  // Kopie lokalne: publikowanie wewnatrz callbacku nadpisuje bufor PubSubClient
  String topic = topicIn;
  char buf[96];
  unsigned int l = length < sizeof(buf) - 1 ? length : sizeof(buf) - 1;
  memcpy(buf, payload, l); buf[l] = '\0';
  String message = buf;
  message.trim();
  message.toLowerCase();

  DBG.print("Message arrived on topic: ["); DBG.print(topic); DBG.print("], "); DBG.println(message);

  // Tematy dla HA (climate)
  if (topic == set_mode_topic) { cmdMode(message); return; }
  if (topic == set_temp_topic) { cmdTemp(message); return; }
  if (topic == set_fan_topic)  { cmdFan(message);  return; }

  // Komendy tekstowe na ESP_10_inCommand
  if (message == "query") {
    xyeQuery();
  } else if (message == "poll_on") {
    pollingOn = true;
  } else if (message == "poll_off") {
    pollingOn = false;
  } else if (message.startsWith("addr ")) {        // np. "addr 1"
    xyeAddr = (uint8_t)message.substring(5).toInt();
    dbg("XYE addr = " + String(xyeAddr));
  } else if (message.startsWith("mode ")) {
    String a = message.substring(5); a.trim(); cmdMode(a);
  } else if (message.startsWith("temp ")) {
    String a = message.substring(5); a.trim(); cmdTemp(a);
  } else if (message.startsWith("fan ")) {
    String a = message.substring(4); a.trim(); cmdFan(a);
  } else if (message.startsWith("setraw ")) {
    cmdSetRaw(message.substring(7));
  } else if (message.startsWith("sniff")) {      // "sniff" albo "sniff 5" (sekund) - tylko nasluch
    int sec = message.length() > 6 ? message.substring(6).toInt() : 3;
    if (sec < 1 || sec > 10) sec = 3;
    uint8_t b[96]; int k = 0;
    unsigned long t0 = millis();
    while (millis() - t0 < (unsigned long)sec * 1000UL) {
      while (Serial.available() && k < (int)sizeof(b)) b[k++] = Serial.read();
      if (k >= (int)sizeof(b)) { dbg("SNIFF: " + toHex(b, k)); k = 0; }
      yield(); ArduinoOTA.handle();
    }
    dbg("SNIFF " + String(sec) + " s, bajtow: " + String(k) + (k ? String(String(" -> ") + toHex(b, k)) : String("")));
  } else if (message == "info") {
    dbg("INFO ip=" + WiFi.localIP().toString() + " rssi=" + String(WiFi.RSSI()) +
        " addr=" + String(xyeAddr) + " poll=" + String(pollingOn ? "on" : "off") +
        " uptime_s=" + String(millis() / 1000) + " heap=" + String(ESP.getFreeHeap()) +
        " stan=" + (st.valid ? String(modeName(st.mode)) + "/" + fanName(st.fan) + "/" + String(st.setpoint) : String("brak")));
  } else if (message == "reset") {
    DBG.println("Resetting ESP module.");
    delay(1000);
    ESP.restart();
  }
}

// ************************** MQTT reconnect **************************
// Bez blokujacej petli, zeby OTA dzialalo nawet gdy broker lezy
unsigned long lastMqttTry = 0;
void reconnect() {
  if (millis() - lastMqttTry < 5000) return;
  lastMqttTry = millis();
  DBG.print("Attempting MQTT connection...");
  if (client.connect(clientID, userID, userPWD, status_topic, 0, true, "offline")) {
    DBG.println("connected");
    client.publish(status_topic, "online", true);
    client.subscribe(inTopic);
    client.subscribe(set_mode_topic);
    client.subscribe(set_temp_topic);
    client.subscribe(set_fan_topic);
    dbg("Polaczony z MQTT, ip=" + WiFi.localIP().toString() + ", reset: " + ESP.getResetReason());
  } else {
    DBG.print("failed, rc="); DBG.println(client.state());
  }
}

// ************************** SETUP **************************
void setup() {
  DBG.begin(DBG_BAUD);
  DBG.setDebugOutput(false);
  DBG.println("Booting klima XYE v5.1 (MAX485 na RX/TX, DE=D1, sterowanie 0xC3)");

  pinMode(XYE_DE, OUTPUT);
  digitalWrite(XYE_DE, LOW);            // start w trybie odbioru
  Serial.begin(XYE_BAUD, SERIAL_8N1);   // UART0 -> MAX485 -> XYE
  // v5.1: BEZ Serial.swap() - MAX485 na zwyklych RX/TX Wemosa (GPIO3/GPIO1)

  WiFi.mode(WIFI_STA);
  WiFi.hostname(devname);
  WiFi.begin(ssid, password);
  while (WiFi.waitForConnectResult() != WL_CONNECTED) {
    DBG.println("Connection Failed! Rebooting...");
    delay(5000);
    ESP.restart();
  }

  ArduinoOTA.setPort(8266);
  ArduinoOTA.setHostname(devname);
  ArduinoOTA.setPassword((const char *)OTA_USER_PWD);
  ArduinoOTA.onStart([]() { DBG.println("OTA Start"); });
  ArduinoOTA.onEnd([]()   { DBG.println("\nOTA End"); });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    DBG.printf("Progress: %u%%\r", (progress / (total / 100)));
  });
  ArduinoOTA.onError([](ota_error_t error) {
    DBG.printf("Error[%u]: ", error);
    if (error == OTA_AUTH_ERROR) DBG.println("Auth Failed");
    else if (error == OTA_BEGIN_ERROR) DBG.println("Begin Failed");
    else if (error == OTA_CONNECT_ERROR) DBG.println("Connect Failed");
    else if (error == OTA_RECEIVE_ERROR) DBG.println("Receive Failed");
    else if (error == OTA_END_ERROR) DBG.println("End Failed");
  });
  ArduinoOTA.begin();
  DBG.println("Ready");
  DBG.print("IP address: "); DBG.println(WiFi.localIP());

  client.setServer(mqtt_server, mqtt_port);
  client.setCallback(callback);
  client.setBufferSize(512);
}

// ************************** LOOP **************************
void loop() {
  ArduinoOTA.handle();

  if (!client.connected()) reconnect();
  client.loop();

  unsigned long now = millis();

  // v5: query odswiezajace stan ~500 ms po set
  if (pendingQuery && client.connected() && (long)(now - pendingQueryAt) >= 0) {
    pendingQuery = false;
    previousPoll = now;
    xyeQuery();
  }

  if (pollingOn && client.connected() && now - previousPoll > pollEvery) {
    previousPoll = now;
    xyeQuery();
  }

  if (now - previousMillis > watchdog) {
    previousMillis = now;
    client.publish(signalstrength_topic, String(WiFi.RSSI()).c_str(), true);
    DBG.print("Wifi signal strength: "); DBG.print(WiFi.RSSI()); DBG.println(" dB");
  }
  delay(10);
}
