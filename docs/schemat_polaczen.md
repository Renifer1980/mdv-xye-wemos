## Schemat połączeń (szkic v5.1)

Zweryfikowane okablowanie interfejsu XYE kasety MDV MCA3-18HRFN1-QRDA z Wemosem D1 mini i transceiverem MAX485 (szkic v5.1, MAX485 na pinach RX/TX, bez `Serial.swap()`).

Grafika: [`schemat_polaczen.svg`](schemat_polaczen.svg) · [`schemat_polaczen.png`](schemat_polaczen.png).

> **UWAGA:** nie podłączaj 12 V ani 5 V do żadnego GPIO. GPIO ESP8266 pracuje wyłącznie przy 3,3 V.

### Schemat blokowy

```mermaid
flowchart LR
  V12["CN40 «TO WIRE CONTROLLER» (A B E V)<br/>V = +12 V, E = masa"]
  POL["Pololu D24V6F5<br/>12 V → 5 V<br/>SHDN zwarty z VIN"]
  V12 -->|"12 V"| POL

  subgraph Wemos["Wemos D1 mini (ESP8266)"]
    P5V["5V"]
    PG["G"]
    P3V3["3V3"]
    PRX["RX (GPIO3)"]
    PTX["TX (GPIO1)"]
    PD1["D1 (GPIO5)"]
    PD8["D8 wolny"]
  end

  POL -->|"5 V"| P5V
  POL ---|"GND"| PG

  subgraph MAX["Moduł MAX485"]
    VCC["VCC"]
    MGND["GND"]
    RO["RO"]
    DI["DI"]
    DERE["DE i RE zwarte"]
    A["A"]
    B["B"]
  end

  P3V3 -->|"3,3 V"| VCC
  PG ---|"GND"| MGND
  RO -->|"RO → RX"| PRX
  PTX -->|"TX → DI"| DI
  PD1 --> DERE

  subgraph CN3["Złącze CN3 «XYE (CCM RS-485)»<br/>MDV MCA3-18HRFN1-QRDA"]
    X["X"]
    Y["Y"]
    E["E"]
  end

  A -->|"RS-485 A"| X
  B -->|"RS-485 B"| Y
  MGND -->|"masa obowiązkowa"| E

  classDef pwr fill:#FFCDD2,stroke:#B71C1C,color:#1A1A1A
  classDef gnd fill:#EEEEEE,stroke:#212121,color:#1A1A1A
  classDef uart fill:#BBDEFB,stroke:#1565C0,color:#1A1A1A
  classDef tx fill:#C8E6C9,stroke:#2E7D32,color:#1A1A1A
  classDef de fill:#B2DFDB,stroke:#00897B,color:#1A1A1A
  classDef rs fill:#FFE0B2,stroke:#E65100,color:#1A1A1A
  class V12,POL,P5V,P3V3,VCC pwr
  class PG,MGND,E gnd
  class PRX,RO uart
  class PTX,DI tx
  class PD1,DERE de
  class A,B,X,Y rs
```

### Tabela połączeń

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

Na zaciskach X, Y i E złącza CN3 nie ma zasilania; 12 V bierzemy z pinów V (+12 V) i E (masa) złącza CN40 «TO WIRE CONTROLLER». Piny A i B złącza CN40 zostają niepodłączone. Terminator 120 Ω na module MAX485 nie jest używany.

### Uwagi montażowe

- Prędkość magistrali XYE: 4800 baud, 8N1.
- Przy podłączonym module MAX485 do RX/TX odłącz kabel USB — układ CH340 współdzieli te piny.
- Do wgrania przez USB odłącz przewód RO. Na co dzień aktualizacja przez OTA.
- D8 pozostaje wolny: brak problemu startu, rezystor do GND nie jest potrzebny.
- MQTT przez Wi-Fi: komendy na `ESP_10_inCommand`, stan na `ESP_10_klima/#`.
