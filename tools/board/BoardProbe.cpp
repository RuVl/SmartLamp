// Orders for a bare board on USB, for tools/board.py (env d1_mini_board). Never
// for a lamp.
//
// The serial line cannot carry them: its input pin drives the LEDs. The script
// writes them into RTC memory through the chip's own loader, which a reset
// keeps, and the firmware carries them out once it runs. Everything it calls is
// the lamp's real code; what is missing is only the phone that would ask for it.

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <Schedule.h>

extern "C" {
#include <eboot_command.h>
#include <user_interface.h>
}

#include "app/Keys.h"
#include "hal/Database.h"
#include "hal/PowerOns.h"
#include "hal/Storage.h"
#include "net/Config.h"
#include "rollback/Rollback.h"

namespace
{
    constexpr uint32_t kSlot = 100; // of the user's 128 words; nobody else's
    constexpr uint32_t kMagic = 0x44524F42; // "BORD"

    enum Order : uint32_t
    {
        Install = 1, // a = flash address of the image, b = its size: as Update.end() leaves it
        Wipe,        // the panel's "erase everything"
        Settings,    // a = brightness, b = effect id
        Nowhere,     // a network that does not exist is saved: the lamp searches
        ReopenAp,    // a = after so many ms the access point goes; the lamp opens it itself
        ReopenRaw,   // the same without the lamp's watchdog fix: what the SDK alone does
        Restart,
    };

    struct Mail
    {
        uint32_t magic, order, a, b;
    };

    Mail g_mail{};
    bool g_taken = false;
    uint32_t g_lastMs = 0, g_free = 0, g_block = 0, g_minFree = UINT32_MAX, g_minBlock = UINT32_MAX;

    void restart()
    {
        const bool saved = rollback::beforeRestart();
        Serial.printf("board: restart, saved=%d\n", saved);
        Serial.flush();
        ESP.restart();
    }

    void obey()
    {
        Serial.printf("board: order %u %x %x\n", g_mail.order, g_mail.a, g_mail.b);
        switch (g_mail.order)
        {
        case Install:
            {
                eboot_command cmd{};
                cmd.action = ACTION_COPY_RAW;
                cmd.args[0] = g_mail.a;
                cmd.args[1] = 0;
                cmd.args[2] = g_mail.b;
                eboot_command_write(&cmd);
                restart();
                break;
            }
        case Wipe:
            Serial.printf("board: wipe noted %d\n", hal::requestWipe());
            restart();
            break;
        case Settings:
            hal::storage().setInt(app::keys::kBrightness, int32_t(g_mail.a));
            hal::storage().setInt(app::keys::kEffect, int32_t(g_mail.b));
            hal::storage().flush();
            restart();
            break;
        case Nowhere:
            hal::database().set(net::kWifiSsid, "smartlamp-nowhere");
            hal::database().set(net::kWifiPass, "no-such-network");
            hal::storage().flush();
            restart();
            break;
        case ReopenAp: wifi_set_opmode_current(STATION_MODE); break;
        case ReopenRaw:
            wifi_set_opmode_current(STATION_MODE);
            delay(100);
            wifi_set_opmode_current(STATIONAP_MODE);
            WiFi.softAP("board-raw", "board-raw-pass");
            break;
        case Restart: restart(); break;
        default: break;
        }
        Serial.printf("board: done %u\n", g_mail.order);
    }

    void report()
    {
        // The last is the WiFi clock the SDK's watchdog alarm goes by.
        Serial.printf("board: up=%u free=%u blk=%u minfree=%u minblk=%u mode=%d clock=%u\n", uint32_t(millis()), g_free,
                      g_block, g_minFree, g_minBlock, wifi_get_opmode(), READ_PERI_REG(0x3FF20C00));
    }

    bool watch()
    {
        const uint32_t now = millis();
        uint32_t free = 0, block = 0;
        uint8_t frag = 0;
        ESP.getHeapStats(&free, &block, &frag);
        if (free < g_minFree) g_minFree = free;
        if (block < g_minBlock) g_minBlock = block;

        if (g_mail.magic == 0)
        {
            ESP.rtcUserMemoryRead(kSlot, reinterpret_cast<uint32_t*>(&g_mail), sizeof(g_mail));
            uint32_t none = 0; // an order is for one start
            ESP.rtcUserMemoryWrite(kSlot, &none, sizeof(none));
            g_taken = g_mail.magic != kMagic;
            g_mail.magic = kMagic;
        }
        const bool timed = g_mail.order == ReopenAp || g_mail.order == ReopenRaw;
        if (!g_taken && now > (timed ? g_mail.a : 1500))
        {
            g_taken = true;
            schedule_function(obey); // in loop(), like the panel's requests
        }
        if (now - g_lastMs >= 500)
        {
            g_lastMs = now;
            g_free = free;
            g_block = block;
            // From loop(): this function runs in every yield(), also in the
            // middle of a line the lamp is printing.
            schedule_function(report);
        }
        return true;
    }

    const bool g_watching = schedule_recurrent_function_us(watch, 10000);
}
