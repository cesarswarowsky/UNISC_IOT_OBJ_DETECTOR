#pragma once

#include <stddef.h>
#include <stdint.h>
#include "detector.h"

namespace modelStore {
constexpr size_t Capacity = 4;
constexpr uint32_t MaxBytes = 2 * 1024 * 1024;
constexpr size_t MaxClasses = 15;
constexpr size_t ChunkBytes = 3072;

struct Entry {
    uint32_t size, checksum, scratch;
    uint16_t grid;
    uint8_t classes, slot;
    float anchors[AnchorCount][2];
    char name[25];
    char labels[MaxClasses][33];
};
static_assert(sizeof(Entry) == 576, "Model metadata format");

void initialize();
bool available();
uint32_t generation();
const Entry* entries();
const char* arm();
void disarm();
bool authorized(unsigned code);
bool begin(const void* metadata, size_t length, int replace, uint32_t revision);
bool append(uint32_t offset, const void* data, size_t length);
bool commit();
bool remove(size_t id, uint32_t revision);
uint8_t* load(const Entry& entry);
}
