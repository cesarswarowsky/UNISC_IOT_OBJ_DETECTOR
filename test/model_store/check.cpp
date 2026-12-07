#include "model_store.h"
#include "Arduino.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <vector>

extern "C" {
#include "kendryte-standalone-sdk/lib/drivers/include/spi.h"
}

namespace {
constexpr uint32_t DataStart = 0x400000;
constexpr uint32_t CatalogStart = 0xE00000;
constexpr size_t Sector = 4096;
constexpr size_t ModelSize = 9000;
std::vector<uint8_t> flash(16 * 1024 * 1024, 0xFF);
bool writeEnabled = false;
int cutCatalogPage = -1;
bool cutModelWrite = false;
unsigned long ticks = 0;

uint32_t addressOf(const uint8_t* command) {
    return (uint32_t(command[1]) << 16) | (uint32_t(command[2]) << 8) | command[3];
}

using Model = std::array<uint8_t, ModelSize>;

Model sample(uint8_t fill) {
    Model bytes;
    bytes.fill(fill);
    const uint32_t header[] = {3, 0, 0, 1, 0, 5880, 1, 0, 5880, 12, ModelSize - 44};
    memcpy(bytes.data(), header, sizeof(header));
    return bytes;
}

modelStore::Entry entry(const char* name, uint32_t crc) {
    modelStore::Entry metadata{};
    metadata.size = ModelSize;
    metadata.checksum = crc;
    metadata.scratch = 5880;
    metadata.grid = 7;
    metadata.classes = 1;
    for (auto& pair : metadata.anchors) {
        pair[0] = 1;
        pair[1] = 1;
    }
    strcpy(metadata.name, name);
    strcpy(metadata.labels[0], "teclado");
    return metadata;
}

int find(const char* name) {
    for (size_t i = 0; i < modelStore::Capacity; ++i) {
        const auto& item = modelStore::entries()[i];
        if (item.size && strcmp(item.name, name) == 0) return static_cast<int>(i);
    }
    return -1;
}

void send(const Model& bytes, size_t offset = 0) {
    for (; offset < bytes.size(); offset += modelStore::ChunkBytes) {
        const size_t count = std::min(modelStore::ChunkBytes, bytes.size() - offset);
        assert(modelStore::append(offset, bytes.data() + offset, count));
    }
}

void expectStored(int id, const Model& expected) {
    assert(id >= 0);
    auto* data = modelStore::load(modelStore::entries()[id]);
    assert(data != nullptr && memcmp(data, expected.data(), expected.size()) == 0);
    free(data);
}
}

TestSerial Serial;
unsigned long millis() { return ticks; }
void delay(unsigned long milliseconds) { ticks += milliseconds; }
long random(long, long) { return 123456; }

extern "C" void spi_init(int, int, int, size_t, uint32_t) { writeEnabled = false; }
extern "C" uint32_t spi_set_clk_rate(int, uint32_t rate) { return rate; }

extern "C" void spi_send_data_standard(int, int, const uint8_t* command, size_t commandLength,
                                       const uint8_t* data, size_t length) {
    if (command[0] == 0x06) {
        writeEnabled = true;
        return;
    }
    assert(writeEnabled && commandLength == 4);
    writeEnabled = false;
    const uint32_t address = addressOf(command);
    assert(address >= DataStart);
    if (command[0] == 0x20) {
        assert(address % Sector == 0 && address + Sector <= flash.size());
        std::fill_n(flash.begin() + address, Sector, 0xFF);
    } else {
        assert(command[0] == 0x02 && length <= 256 - address % 256 && address + length <= flash.size());
        if ((address >= CatalogStart && static_cast<int>(address % Sector / 256) == cutCatalogPage) ||
            (cutModelWrite && address < CatalogStart)) {
            length = std::min(length, size_t(8));
            cutCatalogPage = -1;
            cutModelWrite = false;
        }
        for (size_t i = 0; i < length; ++i) flash[address + i] &= data[i];
    }
}

extern "C" void spi_receive_data_standard(int, int, const uint8_t* command, size_t commandLength,
                                          uint8_t* data, size_t length) {
    if (command[0] == 0x9F) {
        const uint8_t id[] = {0xEF, 0x40, 0x18};
        assert(length == sizeof(id));
        memcpy(data, id, sizeof(id));
    } else if (command[0] == 0x05) {
        assert(length == 1);
        *data = 0;
    } else {
        assert(command[0] == 0x03 && commandLength == 4);
        const uint32_t address = addressOf(command);
        assert(address + length <= flash.size());
        memcpy(data, flash.data() + address, length);
    }
}

int main() {
    using namespace modelStore;
    const Model original = sample(17);
    const Model replacement = sample(34);
    const Entry newEntry = entry("Novo", 0x2EBC89CD);
    initialize();
    assert(available() && generation() == 0);

    // Fill the catalog so a replacement must use the staging slot.
    for (const char* name : {"Teclado", "Mouse", "Celular", "Chave"}) {
        const Entry metadata = entry(name, 0x32DB8E61);
        assert(begin(&metadata, sizeof(metadata), -1, generation()));
        send(original);
        assert(commit());
    }
    const int id = find("Teclado");
    const uint32_t revision = generation();
    expectStored(id, original);
    assert(!begin(&newEntry, sizeof(newEntry), id, revision - 1));
    assert(!remove(id, revision - 1));

    // Interrupt the upload between blocks and reboot. Only the published copy is visible.
    arm();
    assert(authorized(123456) && begin(&newEntry, sizeof(newEntry), id, revision));
    assert(append(0, replacement.data(), ChunkBytes));
    assert(!commit() && !remove(id, revision));
    initialize();
    assert(generation() == revision && find("Novo") < 0 && !authorized(123456));
    assert(!append(ChunkBytes, replacement.data() + ChunkBytes, ChunkBytes));
    expectStored(id, original);

    // A partially programmed page must fail its read-back check.
    assert(begin(&newEntry, sizeof(newEntry), id, revision));
    cutModelWrite = true;
    assert(!append(0, replacement.data(), ChunkBytes) && !commit());
    initialize();
    expectStored(id, original);

    // A transfer with the wrong checksum must never publish a catalog.
    assert(begin(&newEntry, sizeof(newEntry), id, revision));
    send(original);
    assert(!commit());
    initialize();
    expectStored(id, original);

    assert(begin(&newEntry, sizeof(newEntry), id, revision));
    send(replacement);
    // Interrupt the final page, where the catalog checksum is stored.
    cutCatalogPage = (8 + Capacity * sizeof(Entry)) / 256;
    assert(!commit());
    initialize();
    assert(generation() == revision && find("Novo") < 0);
    expectStored(id, original);

    assert(begin(&newEntry, sizeof(newEntry), id, revision));
    send(replacement);
    assert(commit());
    initialize();
    assert(generation() == revision + 1 && find("Teclado") < 0 && find("Novo") == id);
    expectStored(id, replacement);

    cutCatalogPage = 0;
    assert(!remove(id, revision + 1));
    initialize();
    assert(generation() == revision + 1);
    expectStored(id, replacement);
    assert(remove(id, revision + 1));
    initialize();
    assert(generation() == revision + 2 && find("Novo") < 0);
    assert(begin(&newEntry, sizeof(newEntry), -1, revision + 2));
    send(replacement);
    assert(commit());
    initialize();
    expectStored(find("Novo"), replacement);
    for (const char* name : {"Mouse", "Celular", "Chave"}) expectStored(find(name), original);
}
