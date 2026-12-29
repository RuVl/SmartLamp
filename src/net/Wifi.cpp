#include "Wifi.h"

#include <ESP8266WiFi.h>

#include <memory>
#include <new>

extern "C" {
#include <user_interface.h>
}

#include "Config.h"
#include "Log.h"
#include "Mdns.h"
#include "Mqtt.h"
#include "Ota.h"
#include "Setup.h"
#include "Station.h"
#include "hal/Clock.h"
#include "hal/Database.h"
#include "hal/Mailbox.h"
#include "hal/Storage.h"

// The answers to "<name>.local" have crashed a lamp once before. On a board that
// nobody can reach with a cable a trial build waits this long after the start:
// time enough to put the previous firmware back over WiFi.
#ifndef LAMP_MDNS_DELAY_MS
#define LAMP_MDNS_DELAY_MS 0
#endif

namespace net::wifi
{
    namespace
    {
        // If STA is lost for this long the AP comes back, so the lamp stays
        // reachable when the router is down and not only when it never came up.
        constexpr uint32_t kReopenApAfterMs = 30000;

        // When to try, when to rest, and what went wrong (Station.h).
        Station g_station;
        // A network typed in on the setup page, until it works or fails.
        struct Trial
        {
            String ssid, pass;
        };
        std::unique_ptr<Trial> g_trial;

        uint32_t g_lostSince = 0;
        // The station's state on the previous tick, to catch it coming up
        // however it does: by our attempt or by the SDK repairing a lost
        // connection on its own. Whatever needs the station goes there.
        bool g_stationWasUp = false;
        // WiFi.begin() was called since the last time it came up: MQTT is to
        // connect at once. After a repair by the SDK it recovers by itself.
        bool g_mdnsDue = false; // connected, and not answering to the lamp's name yet
        bool g_began = false;

        hal::Mailbox<uint8_t> g_reason;
        uint8_t g_lastLoggedReason = 0;
        bool g_failureLogged = false;
        String g_lastError; // what the panel shows next to the LED
        bool g_apClosing = false;

        // WiFi.mode() waits for the SDK to finish the switch: esp_delay() in
        // the loop() context, 100 ms at the least and up to a second, and no
        // frame is rendered meanwhile. The SDK call alone returns at once, and
        // nothing here needs the new mode in force before the next tick.
        void switchMode(WiFiMode_t m) { wifi_set_opmode_current(uint8_t(m)); }

        const __FlashStringHelper* reasonText(uint8_t code)
        {
            // 802.11 reason codes plus the Espressif 200+ range; the words are
            // what the owner needs to hear.
            switch (code)
            {
            case 2: // AUTH_EXPIRE
            case 202: // AUTH_FAIL
            case 23: // 802_1X_AUTH_FAILED
                return F("роутер отверг пароль");
            case 15: // 4WAY_HANDSHAKE_TIMEOUT
            case 204: // HANDSHAKE_TIMEOUT
                return F("таймаут handshake - скорее всего неверный пароль");
            case 201: return F("сеть не найдена (нет 2,4 ГГц или другое имя)");
            case 200: return F("пропал сигнал роутера");
            case 203: return F("роутер не принял ассоциацию");
            case 8: return F("отключились сами");
            case 3:
            case 4: return F("роутер закрыл соединение");
            default: return F("неизвестная причина");
            }
        }

        void installReasonHook()
        {
            // The handler object must outlive the registration, hence static.
            static WiFiEventHandler handler = WiFi.onStationModeDisconnected(
                [](const WiFiEventStationModeDisconnected& e) { g_reason.set(uint8_t(e.reason)); });
        }

        void onConnected()
        {
            g_lastError = "";
            g_failureLogged = false;
            if (g_trial != nullptr)
            {
                GyverDBFile& db = hal::database();
                db.set(kWifiSsid, g_trial->ssid);
                db.set(kWifiPass, g_trial->pass);
                g_trial.reset();
                hal::storage().flush();
            }
            logInfo(String(F("WiFi: подключено, IP ")) + WiFi.localIP().toString() +
                    F(", RSSI ") + WiFi.RSSI() + F(" дБм"));
            hal::wallClock().resync();
            ota::start(); // idempotent
            g_mdnsDue = true;
            if (g_began) mqtt::reconnect();
            g_began = false;
            setup::onConnected();
        }

        void onFailed(JoinFailure why)
        {
            if (g_lastError.isEmpty()) g_lastError = F("таймаут подключения");
            // It goes on trying for as long as it takes; one line says so.
            if (!g_failureLogged || g_trial != nullptr)
            {
                logWarn(String(F("WiFi: не удалось подключиться (")) + g_lastError +
                        F("), точка доступа открыта"));
            }
            g_failureLogged = true;
            const bool trial = g_trial != nullptr;
            g_trial.reset();
            // The next attempt goes to the saved network, if there is one.
            if (!configured()) g_station.forget();
            if (trial) setup::onFailed(why);
        }

        // The mode is AP+STA for as long as there is no connection: the panel
        // stays reachable while the station tries.
        void attempt(const String& ssid, const String& pass, bool watched)
        {
            const bool wasUp = WiFi.isConnected();
            if (wasUp)
            {
                logInfo(F("WiFi: рву текущее соединение"));
                // The SDK call and not WiFi.disconnect(), which erases the
                // saved network and with it the derived key (see begin()).
                wifi_station_disconnect();
            }
            g_lastError = "";
            WiFi.mode(WIFI_AP_STA);
            openAccessPoint();
            logInfo(String(F("WiFi: подключаюсь к ")) + ssid);
            WiFi.begin(ssid, pass);
            g_began = true;
            g_station.started(millis(), watched, wasUp);
        }

        void accessPointOnly()
        {
            logInfo(F("WiFi: сеть не задана, работаю точкой доступа"));
            g_station.forget();
            g_mdnsDue = false;
            mdns::stop();
            WiFi.disconnect(); // and forget what the SDK may still have saved
            // The first-start page lists the networks around, which takes the
            // station; nobody else needs it.
            WiFi.mode(setup::pending() ? WIFI_AP_STA : WIFI_AP);
            openAccessPoint();
        }

        void attemptSaved(bool watched)
        {
            GyverDBFile& db = hal::database();
            attempt(db.get(kWifiSsid).toString(), db.get(kWifiPass).toString(), watched);
        }
    }

    void begin()
    {
        GyverDBFile& db = hal::database();
        db.init(kWifiSsid, "");
        db.init(kWifiPass, "");

        // Persistent, so the SDK keeps the station config - and the WPA2 key
        // it derives from the passphrase - in its own flash sector. Deriving
        // that key is 4096 rounds of HMAC-SHA1 in the sys context, close to a
        // second with no frame on the matrix; with the config stored it is
        // paid once, when the credentials change, not on every boot.
        WiFi.persistent(true);
        // AP+STA from the start so the panel is reachable while STA is trying.
        WiFi.mode(WIFI_AP_STA);
        // Station-only mode lets the SDK open modem sleep ("pm open" in the
        // boot log); with the I2S DMA feeding the strip that ends in a hard
        // hang and a hardware-watchdog reset seconds after the AP is closed.
        WiFi.setSleepMode(WIFI_NONE_SLEEP);
        WiFi.hostname(networkName());
        // With the radio on, which feeds the random generator, and before the
        // access point opens with the password decided there.
        setup::choosePassword();
        installReasonHook();

        if (configured())
        {
            attemptSaved(false);
            return;
        }
        accessPointOnly();
    }

    void reconnect()
    {
        g_trial.reset();
        if (configured())
        {
            attemptSaved(true);
            return;
        }
        accessPointOnly();
    }

    void tryNetwork(const String& ssid, const String& pass)
    {
        g_trial.reset(new (std::nothrow) Trial{ssid, pass});
        if (g_trial != nullptr) attempt(ssid, pass, true);
    }

    void openAccessPoint()
    {
        if (!accessPointUp()) switchMode(WIFI_AP_STA);
        g_apClosing = false;
        WiFi.softAP(networkName(), setup::accessPointPassword());
    }

    void tick()
    {
        uint8_t code = 0;
        if (g_reason.take(code) && code != 8) // 8: our own doing
        {
            g_station.reason(code);
            g_lastError = String(reasonText(code)) + F(" [") + code + ']';
            // The SDK retries on its own and repeats the same reason every few
            // seconds; one line per distinct reason is what the log needs.
            if (code != g_lastLoggedReason)
            {
                g_lastLoggedReason = code;
                logWarn(String(F("WiFi: отключено: ")) + g_lastError);
            }
        }

        const uint32_t now = millis();
        switch (g_station.tick(now, WiFi.isConnected(), hasGuests()))
        {
        case Station::Act::Connect:
            {
                // The same call as at the start: with the config unchanged it
                // only starts the search - no flash write, no mode switch.
                GyverDBFile& db = hal::database();
                WiFi.begin(db.get(kWifiSsid).toString(), db.get(kWifiPass).toString());
                g_began = true;
                break;
            }
        case Station::Act::Stop: wifi_station_disconnect();
            break;
        case Station::Act::None: break;
        }
        const JoinFailure failure = g_station.takeFailure();
        if (failure != JoinFailure::None) onFailed(failure);

        const bool up = connected();
        if (up && !g_stationWasUp) onConnected();
        g_stationWasUp = up;

        if (up)
        {
            if (g_mdnsDue && now >= uint32_t(LAMP_MDNS_DELAY_MS))
            {
                g_mdnsDue = false;
                mdns::start(WiFi.localIP());
            }
            g_lostSince = 0;
            g_lastLoggedReason = 0; // the next drop deserves a line again
            // The AP goes away once STA is up and comes back if STA is lost, so
            // the panel is always reachable one way or the other. Not through
            // WiFi.mode() and its wait: the lamp is showing an effect.
            if (accessPointUp() && !g_apClosing && !setup::needsAccessPoint(now))
            {
                g_apClosing = true;
                switchMode(WIFI_STA);
            }
            return;
        }
        if (g_lostSince == 0) g_lostSince = now;
        if (!accessPointUp() && now - g_lostSince >= kReopenApAfterMs)
        {
            openAccessPoint();
            logWarn(F("WiFi: сеть потеряна, точка доступа открыта снова"));
        }
    }

    // While an attempt is being judged the SDK may still report the previous
    // connection.
    bool connected() { return WiFi.isConnected() && !g_station.trying(); }

    bool connecting() { return g_station.trying(); }

    bool hasGuests() { return accessPointUp() && wifi_softap_get_station_num() != 0; }

    bool configured() { return !hal::database().get(kWifiSsid).toString().isEmpty(); }

    const String& networkName() { return lampAddress(); }

    String status()
    {
        if (connected())
        {
            return String(F("подключено, IP ")) + WiFi.localIP().toString() + F(", RSSI ") +
                   WiFi.RSSI() + F(" дБм");
        }
        String s = connecting() ? String(F("подключаюсь…")) : String(F("не подключено"));
        if (!g_lastError.isEmpty()) s += String(F(" · ")) + g_lastError;
        if (accessPointUp()) s += String(F(" · точка доступа ")) + networkName();
        return s;
    }

    bool accessPointUp() { return (WiFi.getMode() & WIFI_AP) != 0; }
}
