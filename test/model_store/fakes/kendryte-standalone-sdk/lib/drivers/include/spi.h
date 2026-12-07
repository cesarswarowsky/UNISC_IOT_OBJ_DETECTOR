#pragma once

#include <stddef.h>
#include <stdint.h>

enum { SPI_DEVICE_3 = 3, SPI_CHIP_SELECT_0 = 0, SPI_WORK_MODE_0 = 0, SPI_FF_STANDARD = 0 };
void spi_init(int device, int workMode, int frameFormat, size_t bits, uint32_t endian);
uint32_t spi_set_clk_rate(int device, uint32_t rate);
void spi_send_data_standard(int device, int chip, const uint8_t* command, size_t commandLength,
                            const uint8_t* data, size_t length);
void spi_receive_data_standard(int device, int chip, const uint8_t* command, size_t commandLength,
                               uint8_t* data, size_t length);
