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

constexpr int AnchorCount = 5;

struct DetectorModel {
    const char* name;
    const unsigned char* weights;
    const char* const* labels;
    int classes;
    int gridWidth;
    int gridHeight;
    float anchors[AnchorCount][2];
    bool letterboxed;
};

constexpr int ModelInputSize = 224;
constexpr int ModelImageHeight = 168;
constexpr int ModelPadding = (ModelInputSize - ModelImageHeight) / 2;
constexpr size_t ModelCount = 2;
extern const DetectorModel models[ModelCount];
size_t outputSize(const DetectorModel& model);
size_t decodeDetections(const DetectorModel& model, const float* output, size_t bytes,
                        Detection (&results)[MaxDetections]);
