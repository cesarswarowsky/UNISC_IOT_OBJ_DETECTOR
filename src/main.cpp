#include <Arduino.h>
#include <Sipeed_OV2640.h>
#include <Sipeed_ST7789.h>
#include <lcd.h>
#include "detector.h"
#include "model_store.h"
#include "unisc_logo.h"
#include "wifi_setup.h"

extern "C" {
#include "kpu.h"
#include "sysctl.h"
}

namespace {
SPIClass lcdSpi(SPI0);
Sipeed_ST7789 lcd(FrameWidth, FrameHeight, lcdSpi);
Sipeed_OV2640 camera(FRAMESIZE_QVGA, PIXFORMAT_RGB565);
enum class Screen { Home, Models, Install, WifiMenu, Detection, Preview, Captured, Error, Wifi };
enum class HomeItem { Models, Wifi, Preview };
const char* const HomeItems[] = {"Selecionar modelos", "Conectar Wi-Fi", "Camera ao vivo"};
constexpr size_t HomeCount = sizeof(HomeItems) / sizeof(HomeItems[0]);
constexpr uint8_t NanoRxPin = 9;
constexpr uint8_t NanoTxPin = 10;
constexpr size_t FramePixels = FrameWidth * FrameHeight;
kpu_model_context_t accelerator{};
volatile bool inferenceComplete = true;
Screen screen = Screen::Home;
Screen captureReturn = Screen::Home;
size_t selectedHome = 0;
size_t selectedModel = 0;
size_t selectedWifi = 0;
bool cameraReady = false;
unsigned long cameraStartedAt = 0;
bool modelReady = false;
uint8_t* installedWeights = nullptr;
DetectorModel installedModel{};
const char* installedLabels[modelStore::MaxClasses]{};
const DetectorModel* activeModel = nullptr;

const modelStore::Entry* installedAt(size_t index) {
    for (size_t i = 0; i < modelStore::Capacity; ++i) {
        const auto& entry = modelStore::entries()[i];
        if (entry.size && index-- == 0) return &entry;
    }
    return nullptr;
}

size_t installMenuIndex() {
    size_t count = ModelCount;
    for (size_t i = 0; i < modelStore::Capacity; ++i) {
        if (modelStore::entries()[i].size) ++count;
    }
    return count;
}
bool nanoSeen = false;
unsigned long lastReport = 0;
unsigned long lastHeartbeat = 0;
const uint16_t* webFrame = nullptr;
wifiSetup::Preview shownPreview = wifiSetup::Preview::Inactive;
constexpr unsigned long ExposureWarmupMs = 400;

constexpr uint16_t rgb565(uint32_t rgb) {
    return ((rgb & 0xf80000) >> 8) | ((rgb & 0x00fc00) >> 5) | ((rgb & 0x0000f8) >> 3);
}

constexpr uint16_t UniscBlue = rgb565(0x13579e);
constexpr uint16_t UniscNavy = rgb565(0x1c467b);
constexpr uint16_t UniscGold = rgb565(0xeec012);
constexpr uint16_t UniscRed = rgb565(0xbc171b);
constexpr uint16_t MenuBackground = rgb565(0xeff4fa);

void printText(int x, int y, const char* text, uint16_t color, uint8_t size = 1) {
    lcd.setTextSize(size);
    lcd.setCursor(x, y);
    lcd.setTextColor(color);
    lcd.print(text);
    lcd.setTextSize(1);
}

void centerText(int y, const char* text, uint16_t color, uint8_t size = 1) {
    printText((FrameWidth - static_cast<int>(strlen(text)) * 6 * size) / 2, y, text, color, size);
}

void showSplash() {
    constexpr int LogoLeft = (FrameWidth - UniscLogoWidth) / 2;
    constexpr int LogoTop = 68;
    constexpr int RowBytes = (UniscLogoWidth + 7) / 8;
    lcd.fillScreen(COLOR_WHITE);
    for (int row = 0; row < UniscLogoHeight; ++row) {
        int start = -1;
        for (int col = 0; col <= UniscLogoWidth; ++col) {
            const bool ink = col < UniscLogoWidth &&
                             (UniscLogo[row * RowBytes + col / 8] & (0x80 >> (col % 8)));
            if (ink && start < 0) start = col;
            if (!ink && start >= 0) {
                lcd.drawFastHLine(LogoLeft + start, LogoTop + row, col - start, UniscBlue);
                start = -1;
            }
        }
    }
    lcd.fillRect(0, 154, FrameWidth, FrameHeight - 154, UniscNavy);
    lcd.fillRect(0, 154, FrameWidth, 4, UniscGold);
    centerText(177, "Detector de objetos", COLOR_WHITE, 2);
    centerText(207, "Iniciando a demonstracao", COLOR_WHITE);
}

void drawLabel(int x, int y, const char* text) {
    const int width = strlen(text) * 6 + 4;
    x = constrain(x, 0, FrameWidth - width);
    y = constrain(y, 0, FrameHeight - 10);
    lcd.fillRect(x, y, width, 10, COLOR_BLACK);
    lcd.setCursor(x + 2, y + 1);
    lcd.setTextColor(COLOR_WHITE);
    lcd.print(text);
}

void panel(const char* title, const char* detail, const char* controls, uint16_t accent = UniscGold) {
    lcd.fillScreen(MenuBackground);
    lcd.fillRect(0, 0, FrameWidth, 58, UniscNavy);
    lcd.fillRect(0, 58, FrameWidth, 4, accent);
    printText(16, 12, "UNISC", COLOR_WHITE);
    printText(16, 32, title, COLOR_WHITE, 2);
    printText(16, 78, detail, UniscNavy);
    lcd.fillRect(0, 199, FrameWidth, FrameHeight - 199, UniscNavy);
    printText(16, 216, controls, COLOR_WHITE);
}

void showMenu(Screen menu = Screen::Home) {
    screen = menu;
    const bool home = menu == Screen::Home;
    const bool wifiMenu = menu == Screen::WifiMenu;
    const bool connected = wifiSetup::state() == wifiSetup::State::Connected;
    char detail[48];
    const char* control = nanoSeen ? "Nano conectado" : "Aguardando Nano...";
    if (connected) {
        snprintf(detail, sizeof(detail), "%s  |  IP %s", control, wifiSetup::address());
    } else if (wifiMenu) {
        snprintf(detail, sizeof(detail), "Wi-Fi desconectado");
    } else {
        snprintf(detail, sizeof(detail), "%s", control);
    }
    panel(home ? "Menu inicial" : wifiMenu ? "Conectar Wi-Fi" : "Selecionar modelos", detail,
          home ? "B1/B2: subir/descer   B2 longo: OK" : "B1 longo: voltar   B2 longo: OK");
    const size_t count = home ? HomeCount : wifiMenu ? 2 : installMenuIndex() + 1;
    const size_t selection = home ? selectedHome : wifiMenu ? selectedWifi : selectedModel;
    const char* wifiItems[] = {"Configurar rede", connected ? "Desconectar Wi-Fi" : "Reconectar rede salva"};
    const size_t first = selection > 2 ? selection - 2 : 0;
    for (size_t i = first; i < count && i < first + 3; ++i) {
        const bool active = i == selection;
        const int top = 96 + 34 * (i - first);
        lcd.fillRect(16, top, FrameWidth - 32, 30, active ? UniscBlue : COLOR_WHITE);
        if (active) lcd.fillRect(16, top, 5, 30, UniscGold);
        const char* label;
        if (home) label = HomeItems[i];
        else if (wifiMenu) label = wifiItems[i];
        else if (i < ModelCount) label = models[i].name;
        else {
            const auto* entry = installedAt(i - ModelCount);
            label = entry ? entry->name : "Gerenciar via Wi-Fi";
        }
        printText(30, top + 7, label,
                  active ? COLOR_WHITE : UniscNavy, 2);
    }
}

void showWifi() {
    using wifiSetup::State;
    const State state = wifiSetup::state();
    if (state == State::Connecting) {
        panel("Conectando Wi-Fi", wifiSetup::message(), "");
    } else if (state == State::Portal) {
        panel("Configurar Wi-Fi", wifiSetup::message(), "B1 longo: cancelar");
        char password[32];
        snprintf(password, sizeof(password), "Senha: %s", wifiSetup::password());
        printText(16, 105, "Rede: UNISC-Detector", UniscNavy, 2);
        printText(16, 136, password, UniscNavy, 2);
        printText(16, 169, "http://192.168.4.1", UniscNavy, 2);
    } else if (state == State::Connected) {
        panel("Wi-Fi conectado", wifiSetup::message(), "B1 longo: voltar");
        printText(16, 114, wifiSetup::address(), UniscNavy, 2);
    } else if (state == State::Disconnected) {
        panel("Wi-Fi desligado", "Rede salva preservada", "B1 longo: voltar");
    } else {
        panel("Configurar Wi-Fi", wifiSetup::message(), "B1 longo: voltar", UniscRed);
    }
}

void showError(const char* message) {
    screen = Screen::Error;
    panel("Falha no detector", message, "B1 longo: voltar", UniscRed);
    Serial.println(message);
}

bool ensureCamera() {
    if (cameraReady) return true;
    if (!camera.begin()) {
        camera.end();
        return false;
    }
    camera.run(true);
    cameraReady = true;
    cameraStartedAt = millis();
    return true;
}

uint16_t* cameraRgb565(uint8_t* frame) {
    const uint8_t* red = camera.getRGB888();
    const uint8_t* green = red + FramePixels;
    const uint8_t* blue = green + FramePixels;
    auto* pixels = reinterpret_cast<uint16_t*>(frame);
    for (size_t i = 0; i < FramePixels; ++i) {
        pixels[i] = ((red[i] & 0xf8) << 8) | ((green[i] & 0xfc) << 3) | (blue[i] >> 3);
    }
    return pixels;
}

uint8_t* prepareLetterbox(const uint8_t* rgb) {
    constexpr int PlaneSize = ModelInputSize * ModelInputSize;
    alignas(128) static uint8_t input[3 * PlaneSize];
    for (int channel = 0; channel < 3; ++channel) {
        const uint8_t* source = rgb + channel * FramePixels;
        uint8_t* plane = input + channel * PlaneSize;
        memset(plane, 114, ModelPadding * ModelInputSize);
        memset(plane + (ModelPadding + ModelImageHeight) * ModelInputSize, 114, ModelPadding * ModelInputSize);
        for (int y = 0; y < ModelImageHeight; ++y) {
            const uint8_t* row = source + (y * FrameHeight / ModelImageHeight) * FrameWidth;
            uint8_t* destination = plane + (y + ModelPadding) * ModelInputSize;
            for (int x = 0; x < ModelInputSize; ++x) {
                destination[x] = row[x * FrameWidth / ModelInputSize];
            }
        }
    }
    return input;
}

void drawCameraFrame(const uint16_t* pixels) {
    static uint32_t spiWords[FramePixels / 2];
    for (size_t i = 0; i < FramePixels; i += 2) {
        // Same RGB565 byte order as the ST7789 driver's solid-color fills.
        spiWords[i / 2] = (static_cast<uint32_t>(pixels[i]) << 16) | pixels[i + 1];
    }
    lcd_set_area(0, 0, FrameWidth - 1, FrameHeight - 1);
    tft_write_word(spiWords, FramePixels / 2);
}

const uint16_t* capturePhoto() {
    if (!inferenceComplete || !ensureCamera()) return nullptr;
    if (webFrame && shownPreview == wifiSetup::preview() && shownPreview != wifiSetup::Preview::Inactive) {
        return webFrame;
    }
    while (millis() - cameraStartedAt < ExposureWarmupMs) {
        if (!camera.snapshot()) return nullptr;
    }
    uint8_t* frame = camera.snapshot();
    if (!frame) return nullptr;

    const uint16_t* photo = cameraRgb565(frame);
    if (wifiSetup::preview() != wifiSetup::Preview::Inactive) {
        webFrame = photo;
        drawCameraFrame(photo);
        return photo;
    }
    if (screen == Screen::Home || screen == Screen::Models || screen == Screen::WifiMenu ||
        screen == Screen::Captured || screen == Screen::Wifi) {
        if (screen != Screen::Captured) captureReturn = screen;
        screen = Screen::Captured;
        drawCameraFrame(photo);
        drawLabel(0, FrameHeight - 10, "Foto capturada | B1 longo: voltar");
        Serial.println("LCD: foto capturada");
    }
    return photo;
}

bool updateWebPreview() {
    using wifiSetup::Preview;
    const Preview mode = wifiSetup::preview();
    if (mode != shownPreview) {
        shownPreview = mode;
        if (mode == Preview::Inactive) {
            webFrame = nullptr;
            if (screen == Screen::Wifi) showWifi();
            if (screen == Screen::Home || screen == Screen::Models || screen == Screen::WifiMenu) showMenu(screen);
        } else if (mode == Preview::Frozen) {
            drawLabel(0, FrameHeight - 10, "Foto congelada | B1 longo: sair");
            Serial.println("LCD: quadro da previa congelado");
        } else {
            webFrame = nullptr;
            if (screen == Screen::Captured || screen == Screen::Error) screen = Screen::Home;
            panel("Camera ao vivo", "Preparando previa do navegador...", "B1 longo: sair");
            Serial.println("LCD: previa web ao vivo");
        }
    }
    if (mode == Preview::Inactive) return false;
    if (mode == Preview::Live && inferenceComplete && ensureCamera()) {
        uint8_t* frame = camera.snapshot();
        if (!frame) webFrame = nullptr;
        if (frame && millis() - cameraStartedAt >= ExposureWarmupMs) {
            webFrame = cameraRgb565(frame);
            drawCameraFrame(webFrame);
            drawLabel(0, FrameHeight - 10, "Previa web ao vivo | B1 longo: sair");
        }
    }
    return true;
}

void startDetection() {
    if (!inferenceComplete) {
        showError("KPU ocupada. Reinicie se persistir.");
        return;
    }
    if (modelReady) {
        kpu_model_free(&accelerator);
        modelReady = false;
    }
    free(installedWeights);
    installedWeights = nullptr;
    accelerator = {};
    if (selectedModel < ModelCount) {
        activeModel = &models[selectedModel];
    } else {
        const auto* entry = installedAt(selectedModel - ModelCount);
        if (!entry) return;
        panel("Carregando modelo...", entry->name, "");
        installedWeights = modelStore::load(*entry);
        if (!installedWeights) {
            showError("Modelo invalido ou RAM insuficiente");
            return;
        }
        for (size_t i = 0; i < entry->classes; ++i) installedLabels[i] = entry->labels[i];
        installedModel = {entry->name, installedWeights, installedLabels, entry->classes, entry->grid, entry->grid, {}, true};
        memcpy(installedModel.anchors, entry->anchors, sizeof(entry->anchors));
        activeModel = &installedModel;
    }
    const DetectorModel& model = *activeModel;
    panel("Carregando modelo...", model.name, "");
    if (kpu_load_kmodel(&accelerator, model.weights) != 0) {
        showError("Falha ao carregar modelo KPU");
        return;
    }
    modelReady = true;
    uint8_t* output;
    size_t bytes;
    if (kpu_get_output(&accelerator, 0, &output, &bytes) != 0 || bytes != outputSize(model)) {
        showError("Formato de saida incompativel");
        return;
    }

    if (!cameraReady) {
        panel("Iniciando camera...", model.name, "");
        if (!ensureCamera()) {
            showError("Falha na camera OV2640");
            return;
        }
    }
    screen = Screen::Detection;
    Serial.printf("Camera e KPU prontas: %s\n", model.name);
}

void handleControl(const char* line) {
    const bool hello = strcmp(line, "UNISC HELLO") == 0;
    const bool up = strcmp(line, "UNISC B1 SHORT") == 0;
    const bool down = strcmp(line, "UNISC B2 SHORT") == 0;
    const bool back = strcmp(line, "UNISC B1 LONG") == 0;
    const bool confirm = strcmp(line, "UNISC B2 LONG") == 0;
    if (!hello && !up && !down && !back && !confirm) return;
    if (!nanoSeen) {
        nanoSeen = true;
        Serial.println("UART Nano -> K210 confirmada");
        if (screen == Screen::Home || screen == Screen::Models || screen == Screen::WifiMenu) showMenu(screen);
    }
    if (hello) return;
    Serial.println(line);
    if (screen == Screen::Install) {
        if (back) {
            modelStore::disarm();
            showMenu(Screen::Models);
        }
        return;
    }
    if (wifiSetup::preview() != wifiSetup::Preview::Inactive) {
        if (back) wifiSetup::endPreview();
        return;
    }
    if (screen == Screen::WifiMenu) {
        if (up || down) {
            selectedWifi = 1 - selectedWifi;
            showMenu(Screen::WifiMenu);
        } else if (confirm) {
            screen = Screen::Wifi;
            if (selectedWifi == 0) {
                panel("Configurar Wi-Fi", "Iniciando portal...", "");
                wifiSetup::open();
            } else if (wifiSetup::state() == wifiSetup::State::Connected) {
                wifiSetup::disconnect();
            } else {
                panel("Conectando Wi-Fi", "Procurando a rede salva...", "B1 longo: cancelar");
                wifiSetup::reconnect();
            }
            showWifi();
        } else if (back) {
            showMenu();
        }
        return;
    }
    if (screen == Screen::Home || screen == Screen::Models) {
        const bool home = screen == Screen::Home;
        if (up || down) {
            const size_t count = home ? HomeCount : installMenuIndex() + 1;
            size_t& selected = home ? selectedHome : selectedModel;
            selected = (selected + (up ? count - 1 : 1)) % count;
            showMenu(screen);
        } else if (confirm) {
            if (!home && selectedModel == installMenuIndex()) {
                if (!modelStore::available()) {
                    showError("Flash de modelos indisponivel");
                } else if (wifiSetup::state() != wifiSetup::State::Connected) {
                    showError("Conecte o Wi-Fi primeiro");
                } else {
                    screen = Screen::Install;
                    randomSeed(micros());
                    const char* code = modelStore::arm();
                    panel("Gerenciar modelos", "Informe o codigo na ferramenta", "B1 longo: cancelar");
                    printText(16, 110, code, UniscNavy, 3);
                    printText(16, 160, wifiSetup::address(), UniscNavy, 2);
                }
            } else if (!home) {
                startDetection();
            } else if (selectedHome == static_cast<size_t>(HomeItem::Models)) {
                showMenu(Screen::Models);
            } else if (selectedHome == static_cast<size_t>(HomeItem::Wifi)) {
                selectedWifi = 0;
                showMenu(Screen::WifiMenu);
            } else if (ensureCamera()) {
                screen = Screen::Preview;
            } else {
                showError("Falha na camera OV2640");
            }
        } else if (back && !home) {
            showMenu();
        }
    } else if (back) {
        if (screen == Screen::Wifi) {
            wifiSetup::close();
            showMenu(Screen::WifiMenu);
        } else if (screen == Screen::Detection) {
            showMenu(Screen::Models);
        } else if (screen == Screen::Captured && captureReturn == Screen::Wifi) {
            screen = Screen::Wifi;
            showWifi();
        } else if (screen == Screen::Captured) {
            showMenu(captureReturn);
        } else {
            showMenu();
        }
    }
}

void readControl() {
    static char line[24];
    static size_t length = 0;
    static bool overflow = false;
    while (Serial1.available()) {
        const int value = Serial1.read();
        if (value == '\r' || value == '\n') {
            if (!overflow && length != 0) {
                line[length] = '\0';
                handleControl(line);
            }
            overflow = false;
            length = 0;
        } else if (length < sizeof(line) - 1 && value > 0) {
            line[length++] = static_cast<char>(value);
        } else {
            overflow = true;
        }
    }
}

void inferenceDone(void*) {
    inferenceComplete = true;
}

void sendHeartbeat(unsigned long now) {
    if (now - lastHeartbeat < 5000) return;
    lastHeartbeat = now;
    Serial1.printf("{\"type\":\"heartbeat\",\"ts\":%lu}\n", now);
}
}

void setup() {
    Serial.begin(115200);
    Serial1.begin(115200, NanoRxPin, NanoTxPin);
    Serial.println("Detector de objetos UNISC");
    lcd.begin(15000000, COLOR_BLACK);
    lcd.setRotation(0);
    sysctl_clock_enable(SYSCTL_CLOCK_AI);
    modelStore::initialize();
    showSplash();
    delay(1800);
    showMenu();
    Serial.println("Menu de modelos pronto");
    wifiSetup::restore();
    if (wifiSetup::state() == wifiSetup::State::Connected) showMenu();
}

void loop() {
    readControl();
    sendHeartbeat(millis());
    const auto previous = wifiSetup::state();
    const uint32_t revision = modelStore::generation();
    wifiSetup::poll(capturePhoto);
    if (revision != modelStore::generation() && screen == Screen::Install) {
        selectedModel = 0;
        showMenu(Screen::Models);
    }
    if (previous != wifiSetup::state()) {
        if (screen == Screen::Wifi) showWifi();
        if (screen == Screen::Home || screen == Screen::Models || screen == Screen::WifiMenu) showMenu(screen);
    }
    if (updateWebPreview()) {
        delay(2);
        return;
    }
    if (screen == Screen::Preview) {
        uint8_t* frame = camera.snapshot();
        if (frame) {
            drawCameraFrame(cameraRgb565(frame));
            drawLabel(0, FrameHeight - 10, "Camera ao vivo | B1 longo: voltar");
        }
        return;
    }
    if (screen != Screen::Detection) {
        delay(2);
        return;
    }
    uint8_t* frame = camera.snapshot();
    if (!frame) return;

    Detection detections[MaxDetections];
    const DetectorModel& model = *activeModel;
    inferenceComplete = false;
    const unsigned long started = millis();
    uint8_t* input = camera.getRGB888();
    if (model.letterboxed) input = prepareLetterbox(input);
    if (kpu_run_kmodel(&accelerator, input, DMAC_CHANNEL4, inferenceDone, nullptr) != 0) {
        inferenceComplete = true;
        showError("Falha ao executar modelo KPU");
        return;
    }
    while (!inferenceComplete && millis() - started < 1000) delay(1);
    if (!inferenceComplete) {
        showError("Tempo limite da inferencia KPU");
        return;
    }
    uint8_t* output = nullptr;
    size_t bytes = 0;
    kpu_get_output(&accelerator, 0, &output, &bytes);
    const size_t count = decodeDetections(model, reinterpret_cast<const float*>(output), bytes, detections);

    drawCameraFrame(cameraRgb565(frame));
    for (size_t index = 0; index < count; ++index) {
        const Detection& detection = detections[index];
        const int percent = static_cast<int>(detection.confidence * 100 + 0.5f);
        lcd.drawRect(detection.x, detection.y, detection.width, detection.height, COLOR_GREEN);
        char label[32];
        snprintf(label, sizeof(label), "%s %d%%", model.labels[detection.category], percent);
        drawLabel(detection.x, detection.y >= 10 ? detection.y - 10 : detection.y + 1, label);
    }
    drawLabel(0, FrameHeight - 10, "B1 longo: voltar");

    const unsigned long now = millis();
    if (now - lastReport >= 1000) {
        lastReport = now;
        Serial.printf("OV2640 | %s | Deteccoes: %u\n", model.name, static_cast<unsigned int>(count));
        if (count > 0) {
            const Detection& best = detections[0];
            const int percent = static_cast<int>(best.confidence * 100 + 0.5f);
            Serial.printf("%s (%d%%)\n", model.labels[best.category], percent);
            Serial1.printf("{\"type\":\"detection\",\"label\":\"%s\",\"confidence\":%d}\n",
                           model.labels[best.category], percent);
        }
    }
}


