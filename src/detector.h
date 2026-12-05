#pragma once

#include <stddef.h>

constexpr int FrameWidth = 320;
constexpr int FrameHeight = 240;
constexpr size_t MaxDetections = 8;

struct Detection {
    int x, y, width, height;
    int category;
    float confidence;
};

extern const char* const labels[];
size_t decodeDetections(const float* output, size_t bytes, Detection (&results)[MaxDetections]);
