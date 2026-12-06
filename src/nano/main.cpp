#include <Arduino.h>

namespace {
constexpr unsigned long DebounceMs = 30;
constexpr unsigned long HoldMs = 700;
constexpr unsigned long HelloIntervalMs = 2000;

struct Button {
    uint8_t pin;
    char id;
    bool rawPressed = false;
    bool pressed = false;
    unsigned long changedAt = 0;
    unsigned long pressedAt = 0;

    Button(uint8_t inputPin, char number) : pin(inputPin), id(number) {}

    void poll(unsigned long now) {
        const bool reading = digitalRead(pin) == LOW;
        if (reading != rawPressed) {
            rawPressed = reading;
            changedAt = now;
        }
        if (pressed == rawPressed || now - changedAt < DebounceMs) return;
        pressed = rawPressed;
        if (pressed) {
            pressedAt = now;
            return;
        }
        Serial.print(F("UNISC B"));
        Serial.print(id);
        Serial.println(now - pressedAt >= HoldMs ? F(" LONG") : F(" SHORT"));
    }
};

Button up(10, '1');
Button down(9, '2');
unsigned long lastHello;
}

void setup() {
    pinMode(up.pin, INPUT_PULLUP);
    pinMode(down.pin, INPUT_PULLUP);
    Serial.begin(115200);
    Serial.println(F("UNISC HELLO"));
    lastHello = millis();
}

void loop() {
    const unsigned long now = millis();
    up.poll(now);
    down.poll(now);
    if (now - lastHello >= HelloIntervalMs) {
        lastHello = now;
        Serial.println(F("UNISC HELLO"));
    }
}
