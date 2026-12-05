# Esquemático Detalhado — Sistema de Identificação de Imagem Windows 11

> Documento consolidado a partir dos esquemáticos fornecidos (imagens e PDF do kit IoT UNISC).
> Última atualização: 2026-12-04

---

## 1. Visão Geral da Arquitetura

```
┌─────────────────────────────────────────────────────────────────┐
│                      PLACA PRINCIPAL (Kit IoT)                  │
│                                                                  │
│  ┌─────────────────────┐         ┌──────────────────────┐       │
│  │  Sipeed M1W / Maix  │         │   Arduino Nano V3    │       │
│  │  Dock (K210 RISC-V) │         │   (ATmega328P 16MHz) │       │
│  │                     │         │                      │       │
│  │  • Câmera OV2640    │         │  • Sensores          │       │
│  │  • LCD ST7789 320×240│         │  • LEDs              │       │
│  │  • USB-Serial COM6  │         │  • Botões            │       │
│  │                     │         │  • Relés             │       │
│  │                     │         │  • RS-485            │       │
│  └──────────┬──────────┘         └──────────┬───────────┘       │
│             │                               │                    │
│             │      LEVEL SHIFTER            │                    │
│             │   (MOSFET 5V↔3.3V bidirecional)│                   │
│             │   ┌──────────────────────┐    │                    │
│             │   │ 2 canais UART        │    │                    │
│             │   │ TX/RX invertidos     │    │                    │
│             │   └──────────────────────┘    │                    │
│             │                               │                    │
└─────────────┼───────────────────────────────┼────────────────────┘
              │                               │
        USB (COM6)                     USB (COM4)
              │                               │
              ▼                               ▼
        ┌──────────┐                  ┌──────────┐
        │   PC     │                  │   PC     │
        │ (kflash, │                  │(avrdude, │
        │ monitor) │                  │ monitor) │
        └──────────┘                  └──────────┘
```

---

## 2. Sipeed M1W — Maix Dock (K210)

### 2.1 Identificação

| Parâmetro | Valor |
|---|---|
| MCU | Kendryte K210 (dual-core RISC-V 64-bit @ 400MHz) |
| RAM | 6 MB (SRAM) + 2 MB (AI MEM) |
| Flash | 16 MB (SPI flash onboard) |
| KPU | Acelerador de rede neural (convolution engine) |
| USB-Serial | CH340 → **COM6** (configuração atual) |
| Framework | MaixDuino (PlatformIO `kendryte210`) |

### 2.2 Pinos — Bloco JTAG / IO / UART

| Pino Físico | Nome no Esquemático | Função | Uso no Projeto |
|---|---|---|---|
| IO4 | RX0 / UARTHS_RX | UART debug RX | **COM6** (recebe comandos PC) |
| IO5 | TX0 / UARTHS_TX | UART debug TX | **COM6** (envia debug/prints) |
| IO9 | RX_SIPEED / UART externo RX | UART externo RX (U4 terminal 10) |
| IO10 | TX_SIPEED / UART externo TX | UART externo TX (U4 terminal 11) |
| IO11 | BOOT_KEY0 / LED4 | Botão boot + LED | LED4 acende (não controlado) |
| — | TCK_100 | JTAG TCK | Debug/JTAG |
| — | TDI | JTAG TDI | Debug/JTAG |
| — | TMS | JTAG TMS | Debug/JTAG |
| — | TDO | JTAG TDO | Debug/JTAG |
| — | ISP_RX | ISP RX | Bootloader ISP |
| — | ISP_TX | ISP TX | Bootloader ISP |
| — | WIFI_TX_MCU_RX | ESP8285 TX → K210 RX | WiFi (não usado) |
| — | WIFI_RX_MCU_TX | K210 TX → ESP8285 RX | WiFi (não usado) |
| — | WIFI_EN | WiFi enable | WiFi (não usado) |
| — | BOTAO3 | Botão 3 | Não usado |
| — | LED_G | LED verde | Não usado |
| — | LED_R | LED vermelho | Não usado |
| — | LED_B | LED azul | Não usado |
| — | BOOT_KEY0 | Botão boot | Reset/boot |

> \* Os labels RX_SIPEED/TX_SIPEED no esquemático estavam **invertidos** em relação ao funcionamento real. Verificado empiricamente: **TX=IO10, RX=IO11** funciona com o Arduino.

### 2.3 Pinos — Câmera OV2640 (interface DVP)

| Pino | Função | Descrição |
|---|---|---|
| DVP_D0–D7 | Data bus | 8 bits de dados paralelos do sensor |
| DVP_PCK | Pixel clock | Clock do pixel (~24 MHz típico) |
| DVP_XCLK | External clock | Clock externo para o sensor (configurável) |
| DVP_HSYNC | Horizontal sync | Sincronismo horizontal |
| DVP_VSYNC | Vertical sync | Sincronismo vertical |
| DVP_PWDN | Power down | Power-down do sensor |
| DVP_RST | Reset | Reset do sensor |
| DVP_SCL | I2C clock | Configuração do sensor (SCCB/I2C) |
| DVP_SDA | I2C data | Configuração do sensor (SCCB/I2C) |

**Driver usado:** `Sipeed_OV2640` (biblioteca oficial MaixDuino)
- `FRAMESIZE_QVGA` = 320×240
- `PIXFORMAT_RGB565` = 16 bits/pixel
- Frame buffer: ~153.600 bytes

### 2.4 Pinos — LCD ST7789 (SPI0)

| Pino Físico | Função | Descrição |
|---|---|---|
| IO36 | SS / CS | Chip Select SPI0 |
| IO37 | RST | Reset do display |
| IO38 | DCX / DC | Data/Command do display |
| IO39 | SCLK | Clock SPI0 |
| (SPI0_MOSI) | MOSI | Dados (mapeado internamente) |
| (SPI0_MISO) | MISO | Não usado pelo LCD |

**Driver usado:** `Sipeed_ST7789` (biblioteca oficial MaixDuino)
- `SPIClass spi_(SPI0)` — **SPI0 é obrigatório** para LCD onboard
- `lcd.begin(freq, color)` — frequência SPI configurável
- Resolução: 320×240 RGB565
- **Frequência estável confirmada: 15 MHz** (~12 FPS)
- 20 MHz e 26 MHz corrompem a imagem (integridade de sinal)

### 2.5 Pinos — SPI0 / SPI1

| Pino | Função |
|---|---|
| SPI0_CS0 | Chip Select 0 (LCD) |
| SPI0_CS1 | Chip Select 1 |
| SPI0_MISO | Master In Slave Out |
| SPI0_MOSI | Master Out Slave In |
| SPI0_SCLK | Serial Clock |
| SPI1_* | Usado pelo SD card (não há SD nesta placa) |

### 2.6 Pinos — Microfone / I2S / Speaker

| Pino | Função |
|---|---|
| MIC_BCK | Mic bit clock |
| MIC_WS | Mic word select |
| MIC_DAT0–DAT3 | Mic data (4 canais) |
| MIC_LED_DAT | Mic LED data |
| MIC0_WS | Mic0 word select |
| MIC0_DATA | Mic0 data |
| MIC0_BCK | Mic0 bit clock |
| I2S_WS | I2S word select |
| I2S_BCK | I2S bit clock |
| I2S_DA_IO35 | I2S data (IO35) |

> **Não usados neste projeto.**

### 2.7 Configuração UART no Firmware (K210)

Arquivo: `k210-windows-detector/src/config/uart_config.h`

```cpp
#define UART_BAUD_RATE      115200
#define UART_TX_PIN         10  // TX_SIPEED: U4 terminal 11
#define UART_RX_PIN         9   // RX_SIPEED: U4 terminal 10
```

Uso: `Serial1.begin(115200, UART_RX_PIN, UART_TX_PIN)`

> **Atenção:** `Serial` (UARTHS) usa IO4/IO5 → é o debug USB (COM6). `Serial1` é o link externo para o Arduino.

---

## 3. Arduino Nano V3 (ATmega328P)

### 3.1 Identificação

| Parâmetro | Valor |
|---|---|
| MCU | ATmega328P @ 16 MHz |
| RAM | 2 KB |
| Flash | 30 KB (optiboot) |
| USB-Serial | CH340/FTDI → **COM4** (configuração atual) |
| Bootloader | Optiboot (upload @ 115200) |
| Framework | Arduino (PlatformIO `atmelavr`) |

### 3.2 Pinos — Mapeamento Completo (do esquemático do kit)

| Pino Arduino | Pino MCU | Net no Esquemático | Função no Projeto |
|---|---|---|---|
| D13 | PB5 | **RS485_DIR** | Direção RS-485 (DE/RE) |
| D12 | PB4 | D12 / MISO | SPI MISO (não usado) |
| D11 | PB3 | D11 / MOSI | SPI MOSI (não usado) |
| D10 | PB2 | **BOTAO1** | Botão 1 (INPUT_PULLUP) |
| D9 | PB1 | **BOTAO2** | Botão 2 (INPUT_PULLUP) |
| D8 | PB0 | **LED1** | LED 1 (saída) |
| D7 | PD7 | **LED2** | LED 2 (saída) |
| D6 | PD6 | **IR_TX** | Transmissor IR (não usado) |
| D5 | PD5 | **IR_RX** | Receptor IR (não usado) |
| D4 | PD4 | **RELE1** | Relé 1 (saída) |
| D3 | PD3 | **RS485_RX** | RS-485 receive (não usado no link K210) |
| D2 | PD2 | **RS485_TX** | RS-485 transmit (não usado no link K210) |
| D1 | PD1 | **TX_NANO** | UART TX → level shifter → K210 |
| D0 | PD0 | **RX_NANO** | UART RX ← level shifter ← K210 |

### 3.3 Pinos — Analógicos

| Pino | Net no Esquemático | Função |
|---|---|---|
| A0 | **MCP9701A** | Sensor temperatura (saída analógica 10mV/°C) |
| A1 | **NTC** | Termistor NTC (divisor de tensão) |
| A2 | **FONTE** | Monitoramento tensão fonte/bateria |
| A3 | **LDR** | Sensor luminosidade (LDR + resistor) |
| A4 | — | Livre (capacidade I2C SDA) |
| A5 | — | Livre (capacidade I2C SCL) |
| A6 | **+5V** | Referência (somente entrada) |
| A7 | **RELE2** | Relé 2 — **A7 é somente entrada no Nano!** Não pode ser saída digital |

> ⚠️ **RELE2 em A7 é um problema de projeto**: A6/A7 do ATmega328P só funcionam como entradas ADC. Para usar RELE2 seria necessário pino digital externo ou driver.

### 3.4 Alimentação

| Pino | Conexão |
|---|---|
| VIN (pin 15) | +12V via capacitor C7 (100 nF) |
| 5V | Saída regulada 5V |
| 3V3 | Saída regulada 3.3V |
| GND | Terra (2 pinos: 14 e 19) |
| RST | Reset (pinos 13 e 18) |
| REF | AREF (referência ADC) |

### 3.5 Configuração UART no Firmware (Arduino)

Arquivo: `arduino-io-controller/src/config/uart_config.h`

```cpp
#define UART_BAUD_RATE      115200
#define UART_RX_PIN         0   // D0 = RX_NANO
#define UART_TX_PIN         1   // D1 = TX_NANO
```

`Serial` (HardwareSerial0) usa D0/D1 automaticamente — **mesmo barramento do USB-serial**.

---

## 4. Interconexão K210 ↔ Arduino

### 4.1 Level Shifter (Conversor de Nível)

**Componente:** Módulo conversor bidirecional 5V↔3.3V baseado em MOSFETs
- Esquemático marca **BS170** (N-channel) mas o símbolo desenhado é P-channel
- 2 canais independentes (TX e RX)
- LEDs indicadores de atividade no módulo

**Fiação (conforme esquemático do professor - U4 terminal):**

```
K210 IO10 (TX_SIPEED, U4 terminal 11) ──→ [LEVEL SHIFTER] ──→ Arduino D0 (RX_NANO)
K210 IO9 (RX_SIPEED, U4 terminal 10) ←── [LEVEL SHIFTER] ←── Arduino D1 (TX_NANO)
GND comum obrigatório
```

### 4.2 Configuração UART Validada (funcionando)

| Parâmetro | Valor |
|---|---|
| Baud rate | **115200** (testado e funcionando) |
| Formato | 8-N-1 |
| Direção K210→Arduino | IO10 (TX) → level shifter → D0 (RX) |
| Direção Arduino→K210 | D1 (TX) → level shifter → IO9 (RX) |
| Protocolo | JSON por linha (`\n` terminador) |
| K210 USB debug | COM6 (UARTHS: IO4/IO5) |
| Arduino USB debug | COM4 (Serial: D0/D1) |

### 4.3 Teste de Link Realizado

- ✅ K210 envia `{"type":"heartbeat","ts":...}` a cada 5s
- ✅ Arduino recebe e imprime `Heartbeat received from K210`
- ✅ K210→Arduino funcionando (IO10 → D0)
- ❌ Arduino→K210 não está funcionando (D1 → IO11) - possível problema no level shifter unidirecional ou conexão física
- Baud rates testados: 9600, 19200, 115200

---

## 5. RS-485 (Subsistema Arduino)

### 5.1 Transceptor

| Item | Detalhe |
|---|---|
| IC | **LTC485** (U2 no esquemático) |
| Conexão Arduino | D2 (DI/TX), D3 (RO/RX), D13 (DE+RE/DIR) |
| Conector externo | **CN4**: +12V, B (linha -), A (linha +), GND |
| Terminação | Provável resistor no módulo |

### 5.2 Status no Projeto

- ⚠️ **K210 NÃO está conectado ao RS-485** — testado, sem comunicação
- RS-485 é para o Arduino falar com dispositivos externos via CN4
- Implementação RS-485 no firmware foi criada (`rs485_comm.cpp`) mas **desabilitada**

---

## 6. Componentes Eletrônicos Identificados

| Componente | Localização | Função |
|---|---|---|
| **LTC485** | Subsistema Arduino | Transceptor RS-485 (A/B diferencial) |
| **Level shifter MOSFET** | Entre K210 e Arduino | Conversão 5V↔3.3V bidirecional (2ch UART) |
| **C7 100nF** | VIN do Arduino | Filtro de ruído na alimentação 12V |
| **LEDs Sipeed** | K210 board | LED_G, LED_R, LED_B, LED3-, LED4 (IO16/17) |
| **Botões** | Ambos | BOTAO1/2 (Arduino D9/D10), BOTAO3 (K210), BOOT_KEY0 (K210 IO17) |
| **MCP9701A** | Arduino A0 | Sensor temp analógico (10 mV/°C, -40~125°C) |
| **NTC** | Arduino A1 | Termistor (precisa divisor de tensão) |
| **LDR** | Arduino A3 | Sensor de luz ambiente |
| **Sensor FONTE** | Arduino A2 | Divisor para medir tensão 12V/5V |
| **ESP8285** | K210 board | WiFi (presente mas não usado) |
| **CH340** | Ambos | USB-serial (COM6 K210, COM4 Arduino) |

---

## 7. Mapa de Conexões — Resumo Executivo

### K210 — O que está em uso

| Recurso | Pinos | Status |
|---|---|---|
| Câmera OV2640 | DVP_* + I2C | ✅ Funcionando (320×240 RGB565) |
| LCD ST7789 | IO36-39 + SPI0 | ✅ Funcionando (15 MHz, ~12 FPS) |
| UART debug | IO4/IO5 (UARTHS) | ✅ COM6 — monitor + upload |
| UART externo | IO9/IO10 (Serial1) | ⚠️ Configurado para IO9/IO10 conforme esquemático |
| WiFi ESP8285 | WIFI_* | ❌ Não usado |
| Microfone/I2S | MIC_*, I2S_* | ❌ Não usado |
| SD card | SPI1 | ❌ Placa não tem slot SD |

### Arduino — O que está em uso

| Recurso | Pinos | Status |
|---|---|---|
| UART link K210 | D0/D1 (Serial) | ⚠️ K210→Arduino funcionando, Arduino→K210 não funciona |
| LED1 | D8 | ✅ Funciona |
| LED2 | D7 | ✅ Funciona |
| BOTAO1 | D10 | ✅ Funciona |
| BOTAO2 | D9 | ✅ Funciona |
| RELE1 | D4 | ⚠️ Configurado, não testado |
| RELE2 | A7 | ❌ Impossível (A7 só entrada) |
| RS-485 | D2/D3/D13 | ⚠️ Implementado, sem uso |
| Sensores A0-A3 | MCP9701A, NTC, FONTE, LDR | ⚠️ Configurados, não implementados |

### Entre os MCUs

| Sinal | Origem | Destino | Meio | Status |
|---|---|---|---|---|
| UART K210→Arduino | IO10 (TX) | D0 (RX_NANO) | Level shifter | ✅ Funcionando |
| UART Arduino→K210 | D1 (TX_NANO) | IO9 (RX) | Level shifter | ⚠️ A testar com IO9/IO10 |
| GND | Comum | Comum | Trilha da placa | ✅ |

---

## 8. Observações e Ressalvas do Esquemático

1. **`RX_SIPEED`/`TX_SIPEED` invertidos**: Os labels do esquemático sugerem IO10=RX e IO11=TX, mas o funcionamento real validado é **IO10=TX, IO11=RX**. Possível erro de nomenclatura no esquemático original ou no level shifter.

2. **MOSFET do level shifter**: Marcado BS170 (N-channel) mas desenhado como P-channel — verificar componente real na placa se houver problemas.

3. **RELE2 em A7**: Erro de projeto — A6/A7 são somente entradas no ATmega328P. Relé 2 não pode ser acionado por esse pino.

4. **Sem SD card**: A placa não possui slot SD — templates devem ser embutidos em flash (16MB disponível, usando <2%).

5. **RS-485 isolado**: O barramento RS-485 (LTC485 + CN4) serve apenas ao Arduino para comunicação externa, não conecta o K210.

6. **Diagrama de blocos original** (`Board_Schematic.pdf`): É um diagrama de interconexão de 1 página, não um esquemático elétrico completo com nets e componentes.

7. **Arduino→K210 não funciona**: Apesar de a comunicação K210→Arduino funcionar perfeitamente, a direção inversa (Arduino→K210) não está funcionando. Possíveis causas:
   - Level shifter pode ser unidirecional (apenas um canal funcional)
   - Conexão física D1→IO11 pode estar quebrada
   - MOSFET do canal RX pode estar defeituoso

---

## 9. Fontes

- Imagens de esquemático fornecidas pelo usuário (K210 Maix Dock, Arduino Nano, RS-485, level shifter)
- `Board_Schematic.pdf` — diagrama de blocos do kit IoT UNISC (IOT2107R0)
- Configurações validadas em firmware:
  - `k210-windows-detector/src/config/uart_config.h`
  - `k210-windows-detector/src/config/lcd_config.h`
  - `arduino-io-controller/src/config/pin_config.h`
  - `arduino-io-controller/src/config/uart_config.h`
- Testes empíricos de comunicação UART (9600→115200 baud)
- Configuração atual de portas COM: K210=COM6, Arduino=COM4
