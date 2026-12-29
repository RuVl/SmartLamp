#ifdef LAMP_ROLLBACK
// The guard: the first code of the firmware to run, before the SDK, WiFi, the
// constructors of global objects and setup() - whatever of those crashes, this
// has already counted the start. An error here is cured with a USB cable only.
//
// app_entry() calls this function straight from the bootloader's jump. The
// flash cache is off: only RAM and the chip's ROM can be executed, and
// tools/rollback_check.py fails the build if this file needs anything else.
// .data and .rodata are loaded, .bss is not cleared yet; no millis(), no heap.

#include <c_types.h>
#include <coredecls.h>
#include <mmu_iram.h>
#include <spi_flash.h>
#include <umm_malloc/umm_malloc.h>

#include "Flow.h"
#include "cont.h"

extern "C"
{
    void call_user_start();
    extern cont_t* g_pcont;

    // In the chip's ROM; the bootloader does its work with the same ones.
    int SPIRead(uint32_t at, void* to, uint32_t bytes);
    int SPIWrite(uint32_t at, const void* from, uint32_t bytes);
    int SPIEraseSector(uint32_t sector);
    int ets_printf(const char* format, ...);
    uint32_t ets_wdt_disable(); // the mode it was in
    void ets_wdt_restore(uint32_t mode);
    void ets_wdt_enable(uint32_t mode, uint32_t time, uint32_t time2);
}

namespace
{
    constexpr uint32_t kRtcUser = 0x60001200; // the bootloader's command is its first 32 words

    struct RomFlash
    {
        bool watchdogOff = false;
        uint32_t watchdog = 0;

        ROLLBACK_INLINE bool read(uint32_t at, uint32_t* words, uint32_t bytes) { return SPIRead(at, words, bytes) == 0; }
        ROLLBACK_INLINE bool write(uint32_t at, const uint32_t* words, uint32_t bytes) { return SPIWrite(at, words, bytes) == 0; }

        // Checking a megabyte outlasts the watchdog, and feeding it is the
        // SDK's business. The bootloader copies with it off as well.
        ROLLBACK_INLINE void pause()
        {
            if (watchdogOff) return;
            watchdog = ets_wdt_disable();
            watchdogOff = true;
        }
    };

    cont_t g_loopContext __attribute__((aligned(16)));
}

extern "C" void IRAM_ATTR app_entry_redefinable(void)
{
    {
        RomFlash flash;
        rollback::Record record;
        uint32_t words[rollback::kPiece / 4];
        volatile uint32_t& power = reinterpret_cast<volatile uint32_t*>(kRtcUser)[rollback::kPowerSlot];
        const bool powerLost = power != rollback::kPowerKept;
        power = rollback::kPowerKept;
        if (rollback::startUp(flash, record, words, powerLost))
        {
            ets_printf("rollback\n");
            rollback::returnCommand(words);
            for (uint32_t i = 0; i < rollback::kCommandWords; ++i)
                reinterpret_cast<volatile uint32_t*>(kRtcUser)[i] = words[i];
            // Not the chip's reset bit, 0x60000700: after that one the ROM
            // finds no image in the flash and stops for good ("ets_main.c 181"),
            // which no emulator shows. This is how the SDK restarts: into the
            // ROM's reset vector, once the flash has taken the last mark.
            Wait_SPI_Idle(flashchip);
            // About 13 s. The stock bootloader switches the watchdog on after
            // the copy without setting its time. After a watchdog or a reset
            // from outside that is zero, and the firmware just brought back
            // would be cut short at once and start a second time.
            ets_wdt_enable(4, 12, 12);
            reinterpret_cast<void (*)()>(0x40000080)();
            while (true) {}
        }
        if (flash.watchdogOff) ets_wdt_restore(flash.watchdog);
    }

    // From here on this is the core's own version of this function
    // (core_esp8266_app_entry_noextra4k.cpp), which cannot be linked beside
    // ours. It is what disable_extra4k_at_link_time() in main.cpp asks for: the
    // loop() stack in .bss, the SDK's stack left whole for the panel.
    g_pcont = &g_loopContext;
    mmu_wrap_irom_fn(umm_init);
    call_user_start();
}

#endif
