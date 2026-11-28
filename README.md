# mdv-xye-wemos

ESP8266 (Wemos D1 mini) MQTT interface for an MDV/Midea cassette air conditioner over the XYE RS-485 bus on connector CN3. Firmware **v5.1** talks to a MAX485 on UART0 RX/TX at **4800 8N1**, reads and sets mode, fan and setpoint, and publishes state for Home Assistant.

Ten opis jest po polsku.

## Co to jest

Interfejs między kasetą **MDV MCA3-18HRFN1-QRDA** a brokerem MQTT. Szkic Arduino na Wemosie D1 mini (ESP8266) odpytuje i steruje jednostką po magistrali **Midea XYE** (to nie jest Modbus) ze złącza **CN3** oznaczonego jako XYE / CCM RS-485.

Zweryfikowana konfiguracja sprzętowa: Wemos D1 mini + transceiver MAX485 na pinach RX/TX, sterowanie kierunkiem na D1, zasilanie 12 V ze złącza CN40 jednostki wewnętrznej (piny V i E) przez przetwornicę 5 V. D8 pozostaje wolny.

## Lista sprzętu

- Kaseta MDV MCA3-18HRFN1-QRDA (jednostka wewnętrzna, złącze CN3 «XYE (CCM RS-485)»)
- Wemos D1 mini (ESP8266)
- Moduł transceivera MAX485
- Przetwornica Pololu D24V6F5 (12 V → 5 V), zworka SHDN zwarta z VIN
- Zasilanie 12 V ze złącza **CN40 «TO WIRE CONTROLLER»** (piny A, B, E, V): **V = +12 V, E = masa**; piny A i B niepodłączone. Na zaciskach X, Y i E złącza CN3 nie ma zasilania.

## Połączenia

Szczegółowy opis i diagram Mermaid: [`docs/schemat_polaczen.md`](docs/schemat_polaczen.md). Wersja wektorowa: [`docs/schemat_polaczen.svg`](docs/schemat_polaczen.svg).

![Schemat połączeń v5.1](docs/schemat_polaczen.png)

| Źródło | Pin | Cel | Pin | Sygnał |
| --- | --- | --- | --- | --- |
| CN40 «TO WIRE CONTROLLER» | V | Pololu D24V6F5 | VIN | +12 V |
| CN40 «TO WIRE CONTROLLER» | E | masa wspólna | GND | GND zasilania |
| Pololu D24V6F5 | SHDN | Pololu D24V6F5 | VIN | zworka (SHDN zwarty z VIN) |
| Pololu D24V6F5 | VOUT | Wemos D1 mini | 5V | 5 V |
| Pololu D24V6F5 | GND | masa wspólna | GND | GND |
| Wemos D1 mini | G | masa wspólna | GND | GND |
| Wemos D1 mini | 3V3 | Moduł MAX485 | VCC | 3,3 V |
| Wemos D1 mini | RX (GPIO3) | Moduł MAX485 | RO | UART, kierunek RO → RX |
| Wemos D1 mini | TX (GPIO1) | Moduł MAX485 | DI | UART, kierunek TX → DI |
| Wemos D1 mini | D1 (GPIO5) | Moduł MAX485 | DE i RE *(zwarte)* | sterowanie kierunkiem |
| Wemos D1 mini | D8 | — | niepodłączony | wolny; rezystor niepotrzebny |
| Moduł MAX485 | A | CN3 XYE | X | RS-485 A |
| Moduł MAX485 | B | CN3 XYE | Y | RS-485 B |
| Moduł MAX485 / masa wspólna | GND | CN3 XYE | E | masa sygnałowa *(obowiązkowa)* |

Na zaciskach X, Y i E nie ma zasilania. Terminator 120 Ω na module MAX485 nie jest używany.

### Ostrzeżenie

**Nie podłączaj 12 V ani 5 V do żadnego GPIO.** GPIO ESP8266 pracuje wyłącznie przy 3,3 V. VCC modułu MAX485 bierz z pinu 3V3 Wemosa, nie z 5 V — w przeciwnym razie wyjście RO mogłoby podać 5 V na RX i uszkodzić układ.

Przy podłączonym MAX485 do RX/TX odłącz kabel USB (układ CH340 współdzieli te piny). Do pierwszego wgrania przez USB odłącz przewód RO od RX. Na co dzień aktualizacja przez OTA.

## Protokół XYE

Magistrala RS-485 half-duplex, **4800 baud, 8N1**. Domyślny adres jednostki w szkicu to `0`. CRC ramki: `0xFF` minus suma wszystkich bajtów poza bajtem CRC.

Poniższy podział wynika z testów na kasecie MCA3-18HRFN1-QRDA ze szkicem v5.1.

### Zweryfikowane na tej jednostce

- Zapytanie o stan **0xC0** (16 B). Dla adresu 0:

  `AA C0 00 00 80 00 00 00 00 00 00 00 00 3F 81 55`

- Odpowiedź **32 bajty**, początek `AA`, koniec `55`, poprawne CRC.
- Mapa stanu w odpowiedzi C0:
  - bajt **[8]** — tryb
  - bajt **[9]** — wentylator
  - bajt **[10]** — nastawa w °C
- Ramka ustawiania **0xC3** (16 B):

  `AA C3 00 00 80 00  <tryb>  <wentylator>  <nastawa>  00 00 00 00  3C  <CRC>  55`

  (przy adresie jednostki 0; bajt `[2]` to adres, `[13]` = `0xFF - 0xC3` = `0x3C`)
- Kody trybu używane w ramce: `00` off, `80` auto, `81` fan_only, `82` dry, `84` heat, `88` cool.
- Kody wentylatora: `80` auto, `01` high, `02` medium, `04` low.
- Na tej jednostce potwierdzone działanie: zmiana **nastawy** (`temp`), tryby **heat**, **cool** i **off**, wentylator **auto**.
- Przy wyłączonej jednostce (tryb off) nastawa może się nie przyjąć — to obserwacja, nie rozstrzygnięty fakt.

### Niezweryfikowane

- Komendy **`fan medium`** i **`fan high`** są zaimplementowane w szkicu, ale nie zostały potwierdzone na tej jednostce.
- Wzór temperatury `(raw − 0x28) / 2` na bajtach odpowiedzi C0 **[11]–[14]** (publikowane jako T1 / T2A / T2B / T3, tematy `temp_room`, `temp_t2a`, `temp_t2b`, `temp_t3`) pochodzi z opisów społecznościowych. Wyniki wyglądają na wiarygodne (T1 blisko temperatury w pomieszczeniu, T2 spada przy chłodzeniu, T3 reaguje jak wymiennik zewnętrzny), ale wzór nie jest formalnie potwierdzony.

## Tematy MQTT

Prefiks stanu: `ESP_10_klima/`. Komendy tekstowe: `ESP_10_inCommand`. Szkic nie publikuje tematów poleceń z flagą retain — **nie ustawiaj retain na tematach `set/`**, bo po ponownym połączeniu Wemos wykonałby ostatnią komendę jeszcze raz.

### Stan (publikowane przez Wemos)

| Temat | Treść |
| --- | --- |
| `ESP_10_klima/mode` | `off`, `cool`, `heat`, `dry`, `fan_only`, `auto` (albo `unknown`) |
| `ESP_10_klima/fan` | `auto`, `high`, `medium`, `low` (albo `unknown`) |
| `ESP_10_klima/setpoint` | nastawa, liczba całkowita °C |
| `ESP_10_klima/temp_room` | T1, powietrze w pomieszczeniu (wzór niezweryfikowany) |
| `ESP_10_klima/temp_t2a` | T2A, wymiennik wewnętrzny — wejście (wzór niezweryfikowany) |
| `ESP_10_klima/temp_t2b` | T2B, wymiennik wewnętrzny — wyjście (wzór niezweryfikowany) |
| `ESP_10_klima/temp_t3` | T3, wymiennik jednostki zewnętrznej (wzór niezweryfikowany) |
| `ESP_10_klima/status` | LWT: `online` / `offline` (retain) |
| `ESP_10_klima/signalstrength` | RSSI Wi-Fi, co 60 s |
| `ESP_10_klima/xye/raw` | surowa odpowiedź C0 w HEX |
| `ESP_10_klima/xye/set_raw` | ostatni set: `TX … \| RX …` (HEX) |
| `ESP_10_klima/xye/error` | błąd: `timeout`, `crc`, `short_frame` i podobne |
| `ESP_10_klima/debug` | log diagnostyczny (także na Serial1) |

Odpytywanie stanu co 10 s (można wyłączyć komendą `poll_off`). Po każdej ramce set szkic sam robi odświeżające query po około 500 ms.

### Komendy tekstowe na `ESP_10_inCommand`

Wiadomość jest obcinana z białych znaków i zamieniana na małe litery. Dokładna postać, bez cudzysłowów:

| Komenda | Działanie |
| --- | --- |
| `query` | jednorazowe odpytanie C0 |
| `info` | diagnostyka (adres IP, RSSI, adres XYE, polling, uptime, ostatni stan) |
| `mode off\|cool\|heat\|dry\|fan_only\|auto` | zmiana trybu |
| `temp N` | nastawa 16–30 °C, np. `temp 22` |
| `fan auto\|high\|medium\|low` | zmiana wentylatora |
| `setraw` + 16 bajtów HEX | ręczna ramka; CRC na bajcie `[14]` jest zawsze przeliczane; wymagane `AA` na `[0]` i `55` na `[15]` |
| `sniff` albo `sniff 5` | tylko nasłuch, 1–10 s (domyślnie 3) |
| `poll_on` / `poll_off` | włącza albo wyłącza cykliczne odpytywanie |
| `addr N` | adres jednostki XYE (domyślnie 0) |
| `reset` | restart Wemosa |

Każda komenda set wysyła **pełny** stan (tryb, wentylator, nastawa), z jednym zmienionym polem. Podstawą jest ostatnia poprawna odpowiedź C0. Jeśli stan jest starszy niż 15 s, przed wysłaniem set szkic robi świeże query; gdy się nie uda, set jest odrzucany i nic nie idzie na magistralę. Przy starcie nie jest wysyłany żaden set.

### Tematy dla Home Assistant

Te same wartości co w komendach tekstowych:

- `ESP_10_klima/set/mode` — `off`, `cool`, `heat`, `dry`, `fan_only`, `auto`
- `ESP_10_klima/set/temp` — `16`…`30`
- `ESP_10_klima/set/fan` — `auto`, `high`, `medium`, `low`

## Przykład encji MQTT climate w Home Assistant

Konfiguracja ogólna, zbudowana z tematów szkicu. Dostosuj nazwę do swojej instalacji. Nie włączaj retain na tematach poleceń.

```yaml
mqtt:
  climate:
    - name: "Klima MDV"
      unique_id: klima_mdv
      temperature_unit: "C"
      min_temp: 16
      max_temp: 30
      temp_step: 1
      precision: 1.0
      modes:
        - "off"
        - "cool"
        - "heat"
        - "dry"
        - "fan_only"
        - "auto"
      fan_modes:
        - "auto"
        - "high"
        - "medium"
        - "low"
      mode_state_topic: "ESP_10_klima/mode"
      mode_command_topic: "ESP_10_klima/set/mode"
      temperature_state_topic: "ESP_10_klima/setpoint"
      temperature_command_topic: "ESP_10_klima/set/temp"
      current_temperature_topic: "ESP_10_klima/temp_room"
      fan_mode_state_topic: "ESP_10_klima/fan"
      fan_mode_command_topic: "ESP_10_klima/set/fan"
      availability_topic: "ESP_10_klima/status"
      payload_available: "online"
      payload_not_available: "offline"
```

Czujniki T2A / T2B / T3 i surowe ramki można dodać osobnymi encjami MQTT, jeśli są potrzebne.

## Kompilacja i wgrywanie

1. Arduino IDE, płyta **LOLIN(WEMOS) D1 R2 & mini**, rdzeń **ESP8266** (projekt był budowany na rdzeniu 3.1.2).
2. Biblioteki: **PubSubClient** (używana wersja 2.8) oraz **ArduinoOTA** (z rdzenia ESP8266).
3. Skopiuj `klima_xye/secrets.example.h` do `klima_xye/secrets.h` i uzupełnij SSID, dane brokera MQTT oraz hasło OTA. Pliku `secrets.h` nie wgrywaj do repozytorium.
4. Otwórz `klima_xye/klima_xye.ino`.
5. Wgrywanie przez USB: odłącz RO (i najlepiej cały MAX485 od RX/TX), wgraj szkic, potem podłącz z powrotem i zasilaj bez kabla USB.
6. Kolejne aktualizacje przez **OTA**: nazwa hosta `ESP-10-ota-XY485`, port 8266. Zmiana adresu IP Wemosa nie psuje MQTT ani Home Assistant — HA rozmawia z brokerem przez tematy, nie z adresem Wemosa. W IDE trzeba tylko ponownie wybrać port sieciowy.

Diagnostyka: logi idą na **Serial1** (tylko TX, GPIO2 = D4, 115200) oraz na temat `ESP_10_klima/debug`. Dioda na D4 miga przy logach, dlatego szkic nie steruje nią ręcznie. UART0 (Serial) pracuje z klimą przy 4800 8N1 i nie nadaje się do monitora portu.

## Źródła i podziękowania

Mapa protokołu XYE opiera się na społecznościowych opisach i implementacjach, m.in.:

- [xye/xye](https://codeberg.org/xye/xye)
- [reneklootwijk/node-mideahvac](https://github.com/reneklootwijk/node-mideahvac)

Część pól i wzór temperatury pochodzi z tych źródeł i jest w szkicu oznaczona jako do weryfikacji. Za działające na tej kasecie należy uważać wyłącznie to, co jest wymienione wyżej jako zweryfikowane.
