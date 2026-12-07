#include "detector.h"

#include <algorithm>
#include <cmath>

extern "C" const unsigned char detector_model[], face_model[];

namespace {
const char* const objectLabels[] = {
    "Aviao", "Bicicleta", "Passaro", "Barco", "Garrafa", "Onibus", "Carro", "Gato",
    "Cadeira", "Vaca", "Mesa", "Cachorro", "Cavalo", "Moto", "Pessoa",
    "Planta em vaso", "Ovelha", "Sofa", "Trem", "Monitor/TV"
};
const char* const faceLabels[] = {"Rosto"};

constexpr float ConfidenceThreshold = 0.50f;
constexpr float OverlapThreshold = 0.30f;
constexpr int MaxCells = 20 * 15;
Detection candidates[AnchorCount * MaxCells];

float sigmoid(float value) {
    return 1.0f / (1.0f + std::exp(-value));
}

int clip(float value, int upper) {
    return static_cast<int>(std::max(0.0f, std::min(value, static_cast<float>(upper))));
}

float overlap(const Detection& a, const Detection& b) {
    const int width = std::max(0, std::min(a.x + a.width, b.x + b.width) - std::max(a.x, b.x));
    const int height = std::max(0, std::min(a.y + a.height, b.y + b.height) - std::max(a.y, b.y));
    const int intersection = width * height;
    return static_cast<float>(intersection) /
           (a.width * a.height + b.width * b.height - intersection);
}
}

const DetectorModel models[ModelCount] = {
    {"Objetos gerais", detector_model, objectLabels, 20, 10, 7,
     {{1.08f, 1.19f}, {3.42f, 4.41f}, {6.63f, 11.38f}, {9.42f, 5.11f}, {16.62f, 10.52f}}, false},
    {"Rostos", face_model, faceLabels, 1, 20, 15,
     {{1.889f, 2.5245f}, {2.9465f, 3.94056f}, {3.99987f, 5.3658f},
      {5.155437f, 6.718375f}, {6.92275f, 9.01025f}}, false},
};

size_t outputSize(const DetectorModel& model) {
    return model.gridWidth * model.gridHeight * AnchorCount * (5 + model.classes) * sizeof(float);
}

size_t decodeDetections(const DetectorModel& model, const float* output, size_t bytes,
                        Detection (&results)[MaxDetections]) {
    const int cells = model.gridWidth * model.gridHeight;
    if (!output || bytes != outputSize(model) || cells > MaxCells) {
        return 0;
    }

    size_t count = 0;
    const float verticalScale = model.letterboxed ? static_cast<float>(ModelInputSize) / ModelImageHeight : 1.0f;
    const float verticalOffset = model.letterboxed ? static_cast<float>(ModelPadding * FrameHeight) / ModelImageHeight : 0.0f;
    for (int anchor = 0; anchor < AnchorCount; ++anchor) {
        const float* planes = output + anchor * (5 + model.classes) * cells;
        for (int cell = 0; cell < cells; ++cell) {
            const float objectness = sigmoid(planes[4 * cells + cell]);
            if (objectness < ConfidenceThreshold) continue;

            int category = 0;
            const float* scores = planes + 5 * cells + cell;
            for (int index = 1; index < model.classes; ++index) {
                if (scores[index * cells] > scores[category * cells]) category = index;
            }
            const float best = scores[category * cells];
            float sum = 0;
            for (int index = 0; index < model.classes; ++index) {
                sum += std::exp(scores[index * cells] - best);
            }
            const float confidence = objectness / sum;
            if (!std::isfinite(confidence) || confidence < ConfidenceThreshold) continue;

            const float x = (cell % model.gridWidth + sigmoid(planes[cell])) * FrameWidth / model.gridWidth;
            const float y = (cell / model.gridWidth + sigmoid(planes[cells + cell])) *
                            FrameHeight * verticalScale / model.gridHeight - verticalOffset;
            const float halfWidth = std::exp(planes[2 * cells + cell]) * model.anchors[anchor][0] *
                                    FrameWidth / (2 * model.gridWidth);
            const float halfHeight = std::exp(planes[3 * cells + cell]) * model.anchors[anchor][1] *
                                     FrameHeight * verticalScale / (2 * model.gridHeight);
            const int left = clip(x - halfWidth, FrameWidth - 1);
            const int top = clip(y - halfHeight, FrameHeight - 1);
            const int right = clip(x + halfWidth, FrameWidth);
            const int bottom = clip(y + halfHeight, FrameHeight);
            if (right > left && bottom > top) {
                candidates[count++] = {left, top, right - left, bottom - top, category, confidence};
            }
        }
    }

    std::sort(candidates, candidates + count, [](const Detection& a, const Detection& b) {
        return a.confidence > b.confidence;
    });
    size_t selected = 0;
    for (size_t index = 0; index < count && selected < MaxDetections; ++index) {
        const Detection& candidate = candidates[index];
        const bool duplicate = std::any_of(results, results + selected, [&](const Detection& result) {
            return candidate.category == result.category && overlap(candidate, result) > OverlapThreshold;
        });
        if (!duplicate) results[selected++] = candidate;
    }
    return selected;
}
