#include <Arduino.h>
#include <Maix_KPU.h>
#include <Sipeed_OV2640.h>
#include <Sipeed_ST7789.h>
#include "detector.h"

extern "C" uint8_t detector_model[];

namespace {
SPIClass lcdSpi(SPI0);
Sipeed_ST7789 lcd(FrameWidth, FrameHeight, lcdSpi);
Sipeed_OV2640 camera(FRAMESIZE_QVGA, PIXFORMAT_RGB565);
KPUClass accelerator;
bool cameraReady = false;
bool modelReady = false;
unsigned long lastReport = 0;
unsigned long lastHeartbeat = 0;

void drawLabel(int x, int y, const char* text) {
    const int width = strlen(text) * 6 + 4;
    x = constrain(x, 0, FrameWidth - width);
    y = constrain(y, 0, FrameHeight - 10);
    lcd.fillRect(x, y, width, 10, COLOR_BLACK);
    lcd.setCursor(x + 2, y + 1);
    lcd.setTextColor(COLOR_WHITE);
    lcd.print(text);
}

void sendHeartbeat(unsigned long now) {
    if (now - lastHeartbeat < 5000) return;
    lastHeartbeat = now;
    Serial1.printf("{\"type\":\"heartbeat\",\"ts\":%lu}\n", now);
}
}

void setup() {
    Serial.begin(115200);
    Serial1.begin(115200, 9, 10);
    Serial.println("Detector de objetos UNISC");
    lcd.begin(15000000, COLOR_BLACK);
    lcd.setRotation(0);
    drawLabel(8, 8, "Iniciando detector...");
    cameraReady = camera.begin();
    if (!cameraReady) {
        drawLabel(8, 8, "Falha na camera OV2640");
        Serial.println("Falha ao iniciar a camera OV2640");
        return;
    }

    camera.run(true);
    modelReady = accelerator.begin(detector_model) == KPU_ERROR_NONE;
    Serial.println(modelReady ? "Camera e KPU prontos" : "Falha ao carregar o modelo KPU");
}

void loop() {
    sendHeartbeat(millis());
    if (!cameraReady) {
        delay(100);
        return;
    }
    uint8_t* frame = camera.snapshot();
    if (!frame) return;

    Detection detections[MaxDetections];
    size_t count = 0;
    if (modelReady) {
        const unsigned long started = millis();
        if (accelerator.forward(camera.getRGB888(), 4) == KPU_ERROR_NONE) {
            while (!accelerator.isForwardOk() && millis() - started < 1000) {
                delay(1);
            }
            if (accelerator.isForwardOk()) {
                uint8_t* output = nullptr;
                size_t bytes = 0;
                accelerator.getResult(&output, &bytes);
                count = decodeDetections(reinterpret_cast<const float*>(output), bytes, detections);
            } else {
                modelReady = false;
                Serial.println("Tempo limite da inferencia KPU");
            }
        } else {
            modelReady = false;
            Serial.println("Falha ao executar o modelo KPU");
        }
    }

    lcd.drawImage(0, 0, FrameWidth, FrameHeight, reinterpret_cast<uint16_t*>(frame));
    for (size_t index = 0; index < count; ++index) {
        const Detection& detection = detections[index];
        const int percent = static_cast<int>(detection.confidence * 100 + 0.5f);
        lcd.drawRect(detection.x, detection.y, detection.width, detection.height, COLOR_GREEN);
        char label[32];
        snprintf(label, sizeof(label), "%s %d%%", labels[detection.category], percent);
        drawLabel(detection.x, detection.y >= 10 ? detection.y - 10 : detection.y + 1, label);
    }
    if (!modelReady) drawLabel(8, 8, "IA indisponivel");

    const unsigned long now = millis();
    if (now - lastReport >= 1000) {
        lastReport = now;
        Serial.printf("Quadro OV2640 | KPU %s | Objetos: %u\n", modelReady ? "ativa" : "inativa",
                      static_cast<unsigned int>(count));
        if (count > 0) {
            const Detection& best = detections[0];
            const int percent = static_cast<int>(best.confidence * 100 + 0.5f);
            Serial.printf("%s (%d%%)\n", labels[best.category], percent);
            Serial1.printf("{\"type\":\"detection\",\"label\":\"%s\",\"confidence\":%d}\n",
                           labels[best.category], percent);
        }
    }
}


