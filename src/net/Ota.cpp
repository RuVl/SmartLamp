#include "Ota.h"

#include <ArduinoOTA.h>
#include <eboot_command.h>

#include "Config.h"
#include "FirstRun.h"
#include "Log.h"
#include "Mqtt.h"
#include "Setup.h"
#include "app/Lamp.h"
#include "hal/Storage.h"
#include "modules/Store.h"
#include "rollback/Rollback.h"

namespace net::ota
{
    namespace
    {
#ifndef LAMP_RELEASE
        bool g_started = false;
#endif
        bool g_active = false;
    }

    // A lamp for somebody else takes firmware through the panel, or updates
    // itself; nobody there runs espota, and this port asks for no signature.
#ifdef LAMP_RELEASE
    void begin() {}
    void start() {}
    void tick() {}
#else
    void begin()
    {
        ArduinoOTA.setHostname(lampAddress().c_str());
        ArduinoOTA.onStart([]
        {
            g_active = true;
            eboot_command_clear(); // it would point at what is overwritten now
            app::lamp().setStatus(app::Status::Updating);
            // Whatever was pending must reach flash before the partition is
            // rewritten underneath the filesystem driver.
            hal::storage().flush();
            logInfo(F("OTA: начало обновления"));
        });
        ArduinoOTA.onEnd([]
        {
            g_active = false;
            // Between a staged image and the restart that installs it. Whoever
            // flashes by hand is at hand: without a copy it goes on all the same.
            if (!rollback::beforeRestart()) logWarn(F("OTA: прежняя прошивка не сохранена"));
            logInfo(F("OTA: готово, перезагрузка"));
            mqtt::leave(); // ArduinoOTA restarts the lamp itself
#ifdef LAMP_MODULES
            modules::restarting();
#endif
        });
        ArduinoOTA.onError([](ota_error_t e)
        {
            g_active = false;
            logError(String(F("OTA: ошибка ")) + int(e));
        });
    }

    void start()
    {
        if (g_started) return;
        const String own = setup::accessPointPassword();
        const char* pass = firstrun::otaPassword(LAMP_OTA_PASS, own.c_str());
        if (pass == nullptr)
        {
            // Anybody on the home network could flash the lamp.
            logWarn(F("OTA: пароль общеизвестный, приём по espota выключен; прошивка через панель работает"));
            return;
        }
        g_started = true;
        ArduinoOTA.setPassword(pass);
        // Not its own mDNS (net/Mdns.h is ours). That one joins the multicast
        // group on every interface, the access point's included, and when the
        // AP goes away right after the station
        // comes up, lwIP's IGMP timer still reports for the deleted interface
        // through a dangling link-output pointer: Exception (0) in sys context
        // on every boot (igmp_tmr -> new_linkoutput, seen on lamp B). OTA by
        // IP address works without it.
        ArduinoOTA.begin(false);
        logInfo(F("OTA: слушаю"));
    }

    void tick()
    {
        if (g_started) ArduinoOTA.handle();
    }
#endif

    bool active() { return g_active; }
}
