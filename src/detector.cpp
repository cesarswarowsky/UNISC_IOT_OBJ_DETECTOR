#include "detector.h"

#include <algorithm>
#include <cmath>

const char* const labels[] = {
    "Aviao", "Bicicleta", "Passaro", "Barco", "Garrafa", "Onibus", "Carro", "Gato",
    "Cadeira", "Vaca", "Mesa", "Cachorro", "Cavalo", "Moto", "Pessoa",
    "Planta em vaso", "Ovelha", "Sofa", "Trem", "Monitor/TV"
};

namespace {
constexpr int GridWidth = 10;
constexpr int GridHeight = 7;
constexpr int Cells = GridWidth * GridHeight;
constexpr int Classes = sizeof(labels) / sizeof(labels[0]);
constexpr float ConfidenceThreshold = 0.50f;
constexpr float OverlapThreshold = 0.30f;
constexpr float Anchors[][2] = {
    {1.08f, 1.19f}, {3.42f, 4.41f}, {6.63f, 11.38f},
    {9.42f, 5.11f}, {16.62f, 10.52f}
};
constexpr int AnchorCount = sizeof(Anchors) / sizeof(Anchors[0]);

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

size_t decodeDetections(const float* output, size_t bytes, Detection (&results)[MaxDetections]) {
    if (!output || bytes != Cells * AnchorCount * (5 + Classes) * sizeof(float)) {
        return 0;
    }

    Detection candidates[AnchorCount * Cells];
    size_t count = 0;
    for (int anchor = 0; anchor < AnchorCount; ++anchor) {
        const float* planes = output + anchor * (5 + Classes) * Cells;
        for (int cell = 0; cell < Cells; ++cell) {
            const float objectness = sigmoid(planes[4 * Cells + cell]);
            if (objectness < ConfidenceThreshold) continue;

            int category = 0;
            const float* scores = planes + 5 * Cells + cell;
            for (int index = 1; index < Classes; ++index) {
                if (scores[index * Cells] > scores[category * Cells]) category = index;
            }
            const float best = scores[category * Cells];
            float sum = 0;
            for (int index = 0; index < Classes; ++index) {
                sum += std::exp(scores[index * Cells] - best);
            }
            const float confidence = objectness / sum;
            if (!std::isfinite(confidence) || confidence < ConfidenceThreshold) continue;

            const float x = (cell % GridWidth + sigmoid(planes[cell])) * FrameWidth / GridWidth;
            const float y = (cell / GridWidth + sigmoid(planes[Cells + cell])) * FrameHeight / GridHeight;
            const float halfWidth = std::exp(planes[2 * Cells + cell]) * Anchors[anchor][0] *
                                    FrameWidth / (2 * GridWidth);
            const float halfHeight = std::exp(planes[3 * Cells + cell]) * Anchors[anchor][1] *
                                     FrameHeight / (2 * GridHeight);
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
