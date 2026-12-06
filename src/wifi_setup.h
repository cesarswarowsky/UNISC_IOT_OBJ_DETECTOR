#pragma once
#include <stdint.h>

namespace wifiSetup {
enum class State { Idle, Portal, Connecting, Connected, Disconnected, Error };
enum class Preview { Inactive, Live, Frozen };

void restore();
void reconnect();
void disconnect();
void open();
void poll(const uint16_t* (*capture)());
void close();
State state();
Preview preview();
void endPreview();
const char* password();
const char* address();
const char* message();
}
