#include "PowerOns.h"

#include <Arduino.h>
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
}
