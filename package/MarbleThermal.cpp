// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only temperature probe for the two TSENS v2 controllers of marble (SM7475). Boot argument marble-thermal=1
// enables it. The register arithmetic and the zone table are MarbleThermalTable.h, which the host test checks;
// this file only maps the windows, reads them and publishes the result. Nothing here writes a control register.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOPlatformExpert.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include "Thermal/MarbleThermalTable.h"

extern "C" void native_marble_thermal_start(void);
extern "C" {
volatile uint32_t marble_thermal_stats[8];
volatile int32_t marble_thermal_mc[MARBLE_THERMAL_CONTROLLERS][MARBLE_THERMAL_SENSORS];
}
extern "C" {
volatile uint32_t marble_thermal_ctrl[MARBLE_THERMAL_CONTROLLERS];
}

namespace {
// [0] mode, [1] mapped, [2] valid, [3] rounds, [4] version0, [5] version1, [6] failed, [7] enabled
enum { kStatMode, kStatMapped, kStatValid, kStatRounds, kStatVersion0, kStatVersion1, kStatFailed, kStatEnabled };
IOMemoryMap *tmMap[MARBLE_THERMAL_CONTROLLERS], *srotMap[MARBLE_THERMAL_CONTROLLERS];

// Uncached mapping: these are device registers. A cached mapping can return stale status words.
// Both bases are page aligned; the window is rounded up to a full page (the smallest mapping stride) so the
// descriptor never covers a partial page. The register offsets used stay inside MARBLE_THERMAL_WINDOW.
IOMemoryMap *mapRegisters(uint64_t address, uint64_t size) {
    const uint64_t pageSize = 0x1000;
    IODeviceMemory *memory = IODeviceMemory::withRange(address, (size + pageSize - 1) & ~(pageSize - 1));
    IOMemoryMap *mapping = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(memory);
    return mapping;
}

uint32_t read32(IOMemoryMap *map, uint64_t offset) {
    return *reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress() + offset);
}

bool mapAll() {
    for (unsigned c = 0; c < MARBLE_THERMAL_CONTROLLERS; ++c) {
        // DT reg size 0x1ff for both windows. The page-rounded mapping is still only the page of each window
        // (0xc222000, 0xc223000, 0xc263000, 0xc265000); the neighbouring MPM2 sleep counter at 0xc221000 is untouched.
        tmMap[c] = mapRegisters(marble_thermal_tm_base[c], MARBLE_THERMAL_WINDOW);
        srotMap[c] = mapRegisters(marble_thermal_srot_base[c], MARBLE_THERMAL_WINDOW);
        if (!tmMap[c] || !srotMap[c]) return false;
    }
    return true;
}

void readAll() {
    marble_thermal_stats[kStatRounds] = marble_thermal_stats[kStatRounds] + 1;
    uint32_t valid = 0, enabled = 0;
    for (unsigned c = 0; c < MARBLE_THERMAL_CONTROLLERS; ++c) {
        const uint32_t version = read32(srotMap[c], MARBLE_THERMAL_SROT_VERSION);
        const uint32_t control = read32(srotMap[c], MARBLE_THERMAL_SROT_CTRL);
        marble_thermal_ctrl[c] = control;
        if (c == 0) marble_thermal_stats[kStatVersion0] = version;
        if (c == 1) marble_thermal_stats[kStatVersion1] = version;
        for (unsigned s = 0; s < MARBLE_THERMAL_SENSORS; ++s) {
            if (marble_thermal_sensor_enabled(control, s)) enabled++;
            if (!marble_thermal_sensor_enabled(control, s)) {
                marble_thermal_mc[c][s] = MARBLE_THERMAL_NONE;
                continue;
            }
            // Up to three reads, the first valid one wins; a status word with the valid bit clear is not a reading.
            uint32_t status[MARBLE_THERMAL_READ_TRIES];
            for (unsigned r = 0; r < MARBLE_THERMAL_READ_TRIES; ++r)
                status[r] = read32(tmMap[c], MARBLE_THERMAL_TM_STATUS + 4 * s);
            int32_t mc = MARBLE_THERMAL_NONE;
            if (marble_thermal_pick(status, MARBLE_THERMAL_READ_TRIES, &mc)) valid++;
            marble_thermal_mc[c][s] = mc;
        }
    }
    marble_thermal_stats[kStatValid] = valid;
    marble_thermal_stats[kStatEnabled] = enabled;
}
}  // namespace

// The result also goes to the platform registry node, so a host reads it with ioregistry while iOS runs. The
// RootStage-only globals above are not reachable from iOS. Values are millidegrees Celsius, or -1 for no reading.
// The small flat numbers are published as well: they tell a reader why a probe produced no zones (mode, mapped,
// failed, versions, control words) without needing kernel logs.
namespace {
void addNumber(OSDictionary *d, const char *key, long long value) {
    OSNumber *number = OSNumber::withNumber(value, 32);
    if (number) { d->setObject(key, number); number->release(); }
}
void publishZones() {
    IOService *platform = IOService::getPlatform();
    if (!platform) { IOLog("MarbleThermal: no platform node\n"); return; }
    OSDictionary *dictionary = OSDictionary::withCapacity(12);
    if (!dictionary) return;
    // zones is always present, even before any successful reading: rows of -1 mark "no sample".
    OSArray *controllers = OSArray::withCapacity(MARBLE_THERMAL_CONTROLLERS);
    for (unsigned c = 0; controllers && c < MARBLE_THERMAL_CONTROLLERS; ++c) {
        OSArray *row = OSArray::withCapacity(MARBLE_THERMAL_SENSORS);
        for (unsigned s = 0; row && s < MARBLE_THERMAL_SENSORS; ++s) {
            const int32_t mc = marble_thermal_mc[c][s];
            OSNumber *number = OSNumber::withNumber(static_cast<long long>(mc == MARBLE_THERMAL_NONE ? -1 : mc), 32);
            if (number) { row->setObject(number); number->release(); }
        }
        if (row) { controllers->setObject(row); row->release(); }
    }
    if (controllers) { dictionary->setObject("zones", controllers); controllers->release(); }
    addNumber(dictionary, "mode", marble_thermal_stats[kStatMode]);
    addNumber(dictionary, "mapped", marble_thermal_stats[kStatMapped]);
    addNumber(dictionary, "failed", marble_thermal_stats[kStatFailed]);
    addNumber(dictionary, "valid", marble_thermal_stats[kStatValid]);
    addNumber(dictionary, "enabled", marble_thermal_stats[kStatEnabled]);
    addNumber(dictionary, "rounds", marble_thermal_stats[kStatRounds]);
    addNumber(dictionary, "version0", marble_thermal_stats[kStatVersion0]);
    addNumber(dictionary, "version1", marble_thermal_stats[kStatVersion1]);
    addNumber(dictionary, "control0", marble_thermal_ctrl[0]);
    addNumber(dictionary, "control1", marble_thermal_ctrl[1]);
    platform->setProperty("marble-thermal", dictionary);
    // A scalar copy on the platform node as well: it separates "the probe never ran" from "the dictionary was not
    // serialized" when the host reads the registry.
    OSNumber *magic = OSNumber::withNumber(0x54484d4cLL, 32);
    if (magic) { platform->setProperty("marble-thermal-magic", magic); magic->release(); }
    // Dedicated registry node, like the other Marble services (NativeLegacyDisplay publishes the same way and its
    // properties are readable from the host): attached to the platform expert and registered synchronously.
    IOService *node = OSTypeAlloc(IOService);
    if (node) {
        if (node->init()) {
            node->setName("MarbleThermal");
            node->setProperty("marble-thermal", dictionary);
            if (node->attach(platform)) node->registerService(kIOServiceSynchronous);
        }
        node->release();
    }
    dictionary->release();
}
}  // namespace

extern "C" void native_marble_thermal_start(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("marble-thermal", &mode, sizeof(mode)) || mode != 1) return;
    marble_thermal_stats[kStatMode] = mode;
    if (!mapAll()) {
        marble_thermal_stats[kStatFailed] = 1;
        IOLog("MarbleThermal: register window mapping failed\n");
        publishZones();
        return;
    }
    marble_thermal_stats[kStatMapped] = 1;
    readAll();
    publishZones();
    IOLog("MarbleThermal: tsens0 ver=%x tsens1 ver=%x valid=%u/%u enabled\n",
          marble_thermal_stats[kStatVersion0], marble_thermal_stats[kStatVersion1],
          marble_thermal_stats[kStatValid], marble_thermal_stats[kStatEnabled]);
}
