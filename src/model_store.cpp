#include "model_store.h"
#include <Arduino.h>
#undef min
#undef max
#include <algorithm>
#include <cmath>
#include <cstring>
#include <malloc.h>

extern "C" {
#include "kendryte-standalone-sdk/lib/drivers/include/spi.h"
}

namespace modelStore {
namespace {
// The firmware occupies the first 4 MiB. One extra slot stages each upload.
constexpr uint32_t DataStart = 0x400000;
constexpr uint32_t CatalogStart = DataStart + MaxBytes * (Capacity + 1);
constexpr uint32_t Sector = 4096;
static_assert(CatalogStart + 2 * Sector <= 16 * 1024 * 1024, "Model store must fit the onboard flash");
constexpr uint32_t Magic = 0x554E4D31;
constexpr uint32_t MaxScratch = 256 * 1024;
constexpr auto Spi = SPI_DEVICE_3;
constexpr auto Chip = SPI_CHIP_SELECT_0;

struct Catalog {
    uint32_t magic, generation;
    Entry entries[Capacity];
    uint32_t checksum;
};
static_assert(sizeof(Catalog) <= Sector, "Catalog must fit one flash sector");
Catalog catalog{};
bool ready = false;
unsigned activeCopy = 0;
char accessCode[7]{};
unsigned long accessTime = 0;
struct Transfer {
    Entry entry;
    uint32_t offset, checksum;
    int destination;
    bool active;
};
Transfer transfer{};

uint32_t crc(uint32_t value, const void* data, size_t length) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    while (length--) {
        value ^= *bytes++;
        for (int bit = 0; bit < 8; ++bit) value = (value >> 1) ^ (0xEDB88320u & (0u - (value & 1u)));
    }
    return value;
}

void addressCommand(uint8_t (&command)[4], uint8_t operation, uint32_t address) {
    command[0] = operation;
    command[1] = address >> 16;
    command[2] = address >> 8;
    command[3] = address;
}

void readFlash(uint32_t address, void* data, size_t length) {
    uint8_t command[4];
    addressCommand(command, 0x03, address);
    spi_receive_data_standard(Spi, Chip, command, sizeof(command), static_cast<uint8_t*>(data), length);
}

bool waitFlash() {
    constexpr uint8_t command = 0x05;
    const unsigned long started = millis();
    uint8_t status;
    do {
        spi_receive_data_standard(Spi, Chip, &command, 1, &status, 1);
        if (!(status & 1)) return true;
        delay(1);
    } while (millis() - started < 1000);
    return false;
}

bool writeFlash(uint32_t address, const void* data, size_t length) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    constexpr uint8_t enable = 0x06;
    while (length) {
        uint8_t command[4];
        if (address % Sector == 0) {
            addressCommand(command, 0x20, address);
            spi_send_data_standard(Spi, Chip, &enable, 1, nullptr, 0);
            spi_send_data_standard(Spi, Chip, command, sizeof(command), nullptr, 0);
            if (!waitFlash()) return false;
        }
        const size_t page = std::min(length, size_t(256 - address % 256));
        addressCommand(command, 0x02, address);
        spi_send_data_standard(Spi, Chip, &enable, 1, nullptr, 0);
        spi_send_data_standard(Spi, Chip, command, sizeof(command), bytes, page);
        if (!waitFlash()) return false;
        uint8_t check[256];
        readFlash(address, check, page);
        if (memcmp(check, bytes, page) != 0) return false;
        address += page;
        bytes += page;
        length -= page;
    }
    return true;
}

bool validText(const char* text, size_t capacity) {
    for (size_t i = 0; i < capacity; ++i) {
        const char c = text[i];
        if (!c) return i != 0;
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != ' ' && c != '-' && c != '_') return false;
    }
    return false;
}

bool validEntry(const Entry& entry) {
    if (entry.size < 36 || entry.size > MaxBytes || !entry.scratch || entry.scratch > MaxScratch ||
        entry.grid != 7 || !entry.classes || entry.classes > MaxClasses || entry.slot > Capacity ||
        !validText(entry.name, sizeof(entry.name))) return false;
    for (size_t i = 0; i < entry.classes; ++i) {
        if (!validText(entry.labels[i], sizeof(entry.labels[i]))) return false;
    }
    for (const auto& pair : entry.anchors) {
        for (float value : pair) if (!std::isfinite(value) || value <= 0 || value > 64) return false;
    }
    return true;
}

bool validCatalog(const Catalog& candidate) {
    if (candidate.magic != Magic || candidate.checksum !=
        ~crc(~0u, &candidate, offsetof(Catalog, checksum))) return false;
    unsigned slots = 0;
    for (const auto& entry : candidate.entries) {
        if (!entry.size) continue;
        if (!validEntry(entry) || (slots & (1u << entry.slot))) return false;
        slots |= 1u << entry.slot;
    }
    return true;
}

uint32_t modelAddress(const Entry& entry) {
    return DataStart + entry.slot * MaxBytes;
}

bool validHeader(const Entry& entry, const void* data, size_t length) {
    uint32_t header[9];
    if (length < sizeof(header)) return false;
    memcpy(header, data, sizeof(header));
    const uint32_t output = entry.grid * entry.grid * AnchorCount * (5 + entry.classes) * sizeof(float);
    if (header[0] != 3 || header[2] != 0 || !header[3] || header[3] > 128 ||
        header[5] != entry.scratch || header[6] != 1 || header[8] != output ||
        header[7] > entry.scratch || output > entry.scratch - header[7] ||
        sizeof(header) + header[3] * 8 > length) return false;
    uint32_t position = sizeof(header) + header[3] * 8;
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (uint32_t i = 0; i < header[3]; ++i) {
        uint32_t layer[2];
        memcpy(layer, bytes + sizeof(header) + i * sizeof(layer), sizeof(layer));
        if ((layer[0] != 10240 && layer[0] != 12) || !layer[1] || layer[1] > entry.size - position) return false;
        position += layer[1];
    }
    return position == entry.size;
}
}

void initialize() {
    catalog = {};
    activeCopy = 0;
    disarm();
    spi_init(Spi, SPI_WORK_MODE_0, SPI_FF_STANDARD, 8, 0);
    spi_set_clk_rate(Spi, 10000000);
    constexpr uint8_t identify = 0x9F;
    uint8_t id[3]{};
    spi_receive_data_standard(Spi, Chip, &identify, 1, id, sizeof(id));
    ready = id[0] != 0 && id[0] != 255 && id[2] == 0x18 && waitFlash();
    Serial.printf("Flash modelos: %02x %02x %02x (%s)\n", id[0], id[1], id[2], ready ? "ok" : "indisponivel");
    if (!ready) return;
    Catalog candidate;
    for (unsigned copy = 0; copy < 2; ++copy) {
        readFlash(CatalogStart + copy * Sector, &candidate, sizeof(candidate));
        if (validCatalog(candidate) && (catalog.magic != Magic || candidate.generation > catalog.generation)) {
            catalog = candidate;
            activeCopy = copy;
        }
    }
}

bool available() { return ready; }
uint32_t generation() { return catalog.generation; }
const Entry* entries() { return catalog.entries; }

const char* arm() {
    transfer = {};
    snprintf(accessCode, sizeof(accessCode), "%06lu", static_cast<unsigned long>(random(100000, 1000000)));
    accessTime = millis();
    return accessCode;
}

void disarm() {
    accessCode[0] = '\0';
    transfer = {};
}

bool authorized(unsigned code) {
    if (!accessCode[0] || millis() - accessTime >= 120000UL || code != strtoul(accessCode, nullptr, 10)) return false;
    accessTime = millis();
    return true;
}

bool begin(const void* metadata, size_t length, int replace, uint32_t revision) {
    if (!ready || transfer.active || length != sizeof(Entry) || revision != catalog.generation) return false;
    Entry entry;
    memcpy(&entry, metadata, length);
    entry.slot = 0;
    if (!validEntry(entry)) return false;
    int empty = -1;
    unsigned used = 0;
    for (size_t i = 0; i < Capacity; ++i) {
        const auto& installed = catalog.entries[i];
        if (!installed.size) empty = i;
        else {
            used |= 1u << installed.slot;
            if (strcmp(installed.name, entry.name) == 0 && static_cast<int>(i) != replace) return false;
        }
    }
    if (empty >= 0 ? replace != -1 : (replace < 0 || replace >= static_cast<int>(Capacity) ||
                                     catalog.entries[replace].size < entry.size)) return false;
    while (used & (1u << entry.slot)) ++entry.slot;
    transfer = {entry, 0, ~0u, empty >= 0 ? empty : replace, true};
    return true;
}

bool append(uint32_t offset, const void* data, size_t length) {
    if (!transfer.active || offset != transfer.offset ||
        length != std::min<size_t>(ChunkBytes, transfer.entry.size - offset) || !length) return false;
    if ((!offset && !validHeader(transfer.entry, data, length)) ||
        !writeFlash(modelAddress(transfer.entry) + offset, data, length)) {
        transfer.active = false;
        return false;
    }
    transfer.checksum = crc(transfer.checksum, data, length);
    transfer.offset += length;
    return true;
}

static bool publish(Catalog& next) {
    next.magic = Magic;
    ++next.generation;
    next.checksum = ~crc(~0u, &next, offsetof(Catalog, checksum));
    const unsigned copy = 1 - activeCopy;
    if (!writeFlash(CatalogStart + copy * Sector, &next, sizeof(next))) return false;
    catalog = next;
    activeCopy = copy;
    disarm();
    return true;
}

bool commit() {
    if (!transfer.active || transfer.offset != transfer.entry.size || ~transfer.checksum != transfer.entry.checksum) return false;
    Catalog next = catalog;
    next.entries[transfer.destination] = transfer.entry;
    return publish(next);
}

bool remove(size_t id, uint32_t revision) {
    if (!ready || transfer.active || revision != catalog.generation ||
        id >= Capacity || !catalog.entries[id].size) return false;
    Catalog next = catalog;
    next.entries[id] = {};
    return publish(next);
}

uint8_t* load(const Entry& entry) {
    auto* bytes = static_cast<uint8_t*>(memalign(128, entry.size));
    if (!bytes) return nullptr;
    for (uint32_t offset = 0; offset < entry.size; offset += Sector) {
        readFlash(modelAddress(entry) + offset, bytes + offset, std::min(Sector, entry.size - offset));
    }
    if (entry.checksum == ~crc(~0u, bytes, entry.size) && validHeader(entry, bytes, entry.size)) return bytes;
    free(bytes);
    return nullptr;
}
}
