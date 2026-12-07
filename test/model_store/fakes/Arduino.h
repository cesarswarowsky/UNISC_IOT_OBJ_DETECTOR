#pragma once

#include <cstdio>
#include <cstdlib>

unsigned long millis();
void delay(unsigned long milliseconds);
long random(long minimum, long maximum);

struct TestSerial {
    void printf(const char*, ...) {}
};

extern TestSerial Serial;
