#include "PowerOns.h"

#include <Arduino.h>
#include <flash_hal.h>
#include <user_interface.h>

#include "PowerLog.h"

extern "C" uint32_t _EEPROM_start; // from the linker script

namespace hal
{
    namespace
    {
        struct EepromSector
        {
            static uint32_t address() { return uint32_t(&_EEPROM_start) - 0x40200000; }

            // The log is scanned word by word; the flash is read by lines.
            uint32_t line[16];
            uint16_t cached = 0xFFFF;

            uint32_t read(uint16_t i)
            {
                if (cached != i / 16)
                {
                    cached = uint16_t(i / 16);
                    // Unreadable flash looks like another owner's data: no run.
                    if (!ESP.flashRead(address() + cached * sizeof(line), line, sizeof(line))) memset(line, 0, sizeof(line));
                }
                return line[i % 16];
            }

            void write(uint16_t i, uint32_t v)
            {
                cached = 0xFFFF;
                ESP.flashWrite(address() + i * 4u, &v, sizeof(v));
            }

            void erase()
            {
                cached = 0xFFFF;
                ESP.flashEraseSector(address() / 4096);
            }
        };

        uint16_t g_next = 0;

        void eraseUsed(uint32_t from, uint32_t size)
        {
            for (uint32_t at = from; at < from + size; at += 4096)
            {
                // Most of the filesystem has never been written; looking is
                // thirty times faster than erasing.
                uint32_t line[16];
                bool blank = true;
                for (uint32_t i = 0; i < 4096 && blank; i += sizeof(line))
                {
                    blank = ESP.flashRead(at + i, line, sizeof(line));
                    for (const uint32_t w : line) blank = blank && w == 0xFFFFFFFF;
                }
                if (!blank) ESP.flashEraseSector(at / 4096);
                yield();
            }
        }
    }

    uint8_t countPowerOns()
    {
        // The reset pin counts as well: some boards report a power-on as one.
        const uint32_t reason = ESP.getResetInfoPtr()->reason;
        EepromSector sector;
        PowerLog<EepromSector> log(sector);
        const uint8_t n = log.started(reason == REASON_DEFAULT_RST || reason == REASON_EXT_SYS_RST);
        g_next = log.next();
        return n;
    }

    void endPowerOns()
    {
        if (g_next == 0) return;
        EepromSector sector;
        PowerLog<EepromSector>(sector, g_next).stayedOn();
        g_next = 0;
    }

    bool requestWipe()
    {
        EepromSector sector;
        g_next = 0; // the log's place may just have been erased
        return Wipe<EepromSector>::request(sector);
    }

    void wipeIfRequested()
    {
        EepromSector sector;
        if (!Wipe<EepromSector>::wanted(sector)) return;
        Serial.println(F("wipe: erasing the settings"));
        // The SDK keeps the networks in the last three sectors; the one before
        // them is the radio's calibration, nobody's secret.
        const uint32_t end = ESP.getFlashChipSize();
        eraseUsed(end - 3 * 4096, 3 * 4096);
        eraseUsed(FS_PHYS_ADDR, FS_PHYS_SIZE);
        sector.erase();
        Serial.println(F("wipe: done"));
        // The SDK has read its settings before setup(), and must not go on.
        ESP.restart();
    }
}
