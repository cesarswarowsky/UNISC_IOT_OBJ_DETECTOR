#pragma once

#include "detector.h"
#include <stdint.h>

namespace captureBmp {
// A top-down RGB565 bitmap with explicit red, green and blue masks.
constexpr uint8_t Header[] = {
    'B', 'M', 0x42, 0x58, 0x02, 0, 0, 0, 0, 0, 66, 0, 0, 0,
    40, 0, 0, 0, 0x40, 0x01, 0, 0, 0x10, 0xff, 0xff, 0xff,
    1, 0, 16, 0, 3, 0, 0, 0, 0x00, 0x58, 0x02, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0x00, 0xf8, 0, 0, 0xe0, 0x07, 0, 0, 0x1f, 0, 0, 0
};
constexpr size_t PixelBytes = FrameWidth * FrameHeight * sizeof(uint16_t);
constexpr size_t FileBytes = sizeof(Header) + PixelBytes;
static_assert(FrameWidth == 320 && FrameHeight == 240 && FileBytes == 153666,
              "Atualize o cabecalho BMP ao alterar a resolucao.");
}
