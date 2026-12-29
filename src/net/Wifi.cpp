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
#include "WebUi.h"
#include "hal/Clock.h"
#include "hal/Database.h"
#include "hal/Mailbox.h"
#include "hal/Storage.h"

namespace net::wifi
{
    namespace
    {
        // An open page of the lamp's says something every few seconds.
        constexpr uint32_t kPageOpenMs = 30000;

        // When to try, when to look, and what went wrong (Station.h).
        Station g_station;
        // A network typed in on the setup page, until it works or fails.
        struct Trial
        {
            String ssid, pass;
        };
        std::unique_ptr<Trial> g_trial;

        // Our access point, not the SDK's switch: at a start the radio is on
        // with it for a moment, still under whatever name it had.
        bool g_apOpen = false;
        bool g_apClosing = false;
        char g_lookFor[33]; // the scan may read it after the call
        // The station's state on the previous tick, to catch it coming up
        // however it does: by our attempt or by the SDK repairing a lost
        // connection on its own. Whatever needs the station goes there.
        bool g_stationWasUp = false;
        // join() was called since the last time it came up: MQTT is to
        // connect at once. After a repair by the SDK it recovers by itself.
        bool g_began = false;

        hal::Mailbox<uint8_t> g_reason;
        hal::Mailbox<bool> g_scanned;
        uint8_t g_lastLoggedReason = 0;
        bool g_failureLogged = false;
        String g_lastError; // what the panel shows next to the LED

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
                return F("скорее всего, неверный пароль");
            case 201: return F("сеть не найдена (нет 2,4 ГГц или другое имя)");
            case 200: return F("пропал сигнал роутера");
            case 203: return F("роутер не принял лампу");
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
            mdns::stop(); // run() starts it for this connection
            if (g_began) mqtt::reconnect();
            g_began = false;
            setup::onConnected();
        }

        void onFailed(JoinFailure why)
        {
            if (g_lastError.isEmpty()) g_lastError = F("роутер не ответил");
            // It goes on trying for as long as it takes; one line says so.
            if (!g_failureLogged || g_trial != nullptr)
            {
                logWarn(String(F("WiFi: не удалось подключиться (")) + g_lastError + ')');
            }
            g_failureLogged = true;
            const bool trial = g_trial != nullptr;
            g_trial.reset();
            // The next attempt goes to the saved network, if there is one.
            if (!configured()) g_station.forget();
            if (trial) setup::onFailed(why);
        }

        // Joins the network the SDK has on record without writing it there again.
        // WiFi.begin() means to do that and does not: two of the fields it
        // compares the SDK never gives back, so it compares them with whatever
        // the stack held, and mostly writes. To the SDK a written password is a
        // new one, and a new one means a new WPA2 key: 0.9 s in the sys context
        // with no frame on the matrix, and a flash sector.
        void join(const String& ssid, const String& pass)
        {
            station_config known{};
            const bool same = wifi_station_get_config_default(&known) && !ssid.isEmpty() && !known.bssid_set &&
                              strncmp(reinterpret_cast<const char*>(known.ssid), ssid.c_str(), sizeof(known.ssid)) == 0 &&
                              strncmp(reinterpret_cast<const char*>(known.password), pass.c_str(), sizeof(known.password)) == 0;
            if (same && WiFi.enableSTA(true) && wifi_station_connect()) wifi_station_dhcpc_start();
            else WiFi.begin(ssid, pass);
        }

        // The access point stays as it is: open if somebody may be on it,
        // closed on a lamp that has just been switched on.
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
            logInfo(String(F("WiFi: подключаюсь к ")) + ssid);
            join(ssid, pass);
            g_began = true;
            g_station.started(millis(), watched, wasUp);
        }

        void accessPointOnly()
        {
            logInfo(F("WiFi: сеть не задана, работаю точкой доступа"));
            g_station.forget();
            mdns::stop(); // before the station goes, see there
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

        void onScan(void* result, STATUS status)
        {
            bool found = false;
            const size_t n = strlen(g_lookFor);
            for (auto* it = status == OK ? static_cast<bss_info*>(result) : nullptr; it != nullptr; it = STAILQ_NEXT(it, next))
                found |= it->ssid_len == n && memcmp(it->ssid, g_lookFor, n) == 0;
            g_scanned.set(found);
        }

        // Asks one channel for the saved network by name, which a hidden one
        // should answer too. At most 120 ms away from the access point.
        bool look(uint8_t channel)
        {
            strlcpy(g_lookFor, hal::dbString(kWifiSsid).c_str(), sizeof(g_lookFor));
            if (g_lookFor[0] == 0) return false; // just erased in the panel
            scan_config one{};
            one.ssid = reinterpret_cast<uint8*>(g_lookFor);
            one.channel = channel;
            one.show_hidden = 1;
            return wifi_station_scan(&one, onScan);
        }

        bool pageOpen(uint32_t now)
        {
            const auto recent = [now](uint32_t at) { return at != 0 && int32_t(now - at) < int32_t(kPageOpenMs); };
            return recent(web::usedMs()) || recent(setup::usedMs());
        }

        bool radioHasAp() { return (WiFi.getMode() & WIFI_AP) != 0; }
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
        // paid once, when the credentials change, not on every boot - see join().
        WiFi.persistent(true);
        // AP+STA although a lamp with a saved network starts without its access
        // point: tick() closes it at once. This is the mode the core has on
        // record, and with another one there WiFi.softAP() would write flash
        // and wait for the SDK when the access point is needed; and the panel's
        // name server takes its address from it (web::begin()).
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
        if (!radioHasAp()) switchMode(WIFI_AP_STA);
        g_apOpen = true;
        g_apClosing = false;
        WiFi.softAP(networkName(), setup::accessPointPassword());
        // The SDK feeds the hardware watchdog from an alarm at an absolute time
        // of the WiFi clock, and starting an access point sets that clock back
        // to zero. After an hour of light the next feeding would be an hour
        // away. This sets the alarm anew, by the clock as it is now.
        system_soft_wdt_restart();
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

        bool found = false;
        if (g_scanned.take(found)) g_station.scanned(found);

        const uint32_t now = millis();
        const Station::Around around{WiFi.isConnected(), setup::needsAccessPoint(now), pageOpen(now), setup::scanning()};
        switch (g_station.tick(now, around))
        {
        case Station::Act::Look:
            if (!look(g_station.channel())) g_station.scanned(false);
            break;
        case Station::Act::Connect:
            {
                // As at the start: no flash write, no mode switch.
                GyverDBFile& db = hal::database();
                join(db.get(kWifiSsid).toString(), db.get(kWifiPass).toString());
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
            mdns::run(now);
            g_lastLoggedReason = 0; // the next drop deserves a line again
        }
        // While there is no connection the access point stays, so the panel is
        // always reachable one way or the other - after the time in which the
        // lamp looks for the network alone. Not through WiFi.mode() and its
        // wait: the lamp is showing an effect.
        if (g_station.searching() && !g_apOpen)
        {
            openAccessPoint();
            logWarn(F("WiFi: сети нет, точка доступа открыта"));
        }
        else if ((up || g_station.alone()) && radioHasAp() && !g_apClosing && !setup::needsAccessPoint(now))
        {
            g_apOpen = false;
            g_apClosing = true;
            switchMode(WIFI_STA);
        }
    }

    // While an attempt is being judged the SDK may still report the previous
    // connection.
    bool connected() { return WiFi.isConnected() && !g_station.trying(); }

    bool connecting() { return g_station.trying(); }

    bool looking() { return g_station.looking(); }

    bool configured() { return !hal::database().get(kWifiSsid).toString().isEmpty(); }

    const String& networkName() { return lampAddress(); }

    String status()
    {
        if (connected())
        {
            const int32_t rssi = WiFi.RSSI();
            return String(F("подключено, адрес ")) + WiFi.localIP().toString() + F(", сигнал ") +
                   (rssi >= -65 ? F("хороший") : rssi >= -75 ? F("средний") : F("слабый"));
        }
        String s = connecting() ? String(F("подключаюсь…")) : String(F("не подключено"));
        if (!g_lastError.isEmpty()) s += String(F(" · ")) + g_lastError;
        if (accessPointUp()) s += String(F(" · своя сеть лампы ")) + networkName();
        return s;
    }

    bool accessPointUp() { return g_apOpen; }
}
