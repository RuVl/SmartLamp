#include "Setup.h"

#include <ESP8266WiFi.h>

#include <memory>
#include <new>

extern "C" {
#include <user_interface.h>
}

#include "Config.h"
#include "FirstRun.h"
#include "Log.h"
#include "Mdns.h"
#include "NetList.h"
#include "WebUi.h"
#include "Wifi.h"
#include "app/Lamp.h"
#include "hal/Database.h"
#include "hal/PowerOns.h"
#include "hal/Storage.h"

namespace net::setup
{
    namespace
    {
        enum Stage : uint8_t { kUsed = 0, kWaiting = 1, kDone = 2 }; // the kSetup key

        constexpr uint32_t kHelpMs = 10 * 60 * 1000;
        // After the lamp has joined, the phone is still on its access point,
        // reading the address.
        constexpr uint32_t kFarewellMs = 120 * 1000;
        // Longer than anybody keeps the lamp on while flicking the switch, and
        // shorter than it is on in earnest.
        constexpr uint32_t kStayedMs = 8000;
        constexpr uint8_t kHelpPowerOns = 5;
        // The SDK builds its list of everything it heard, ~100 B a network.
        constexpr uint32_t kScanHeap = 10 * 1024;

        // Milliseconds from now, on a clock that wraps. 8 bytes.
        struct Until
        {
            uint32_t from = 0, length = 0;

            void set(uint32_t now, uint32_t ms) { from = now, length = ms; }
            [[nodiscard]] bool active(uint32_t now) const { return length != 0 && now - from < length; }
        };

        uint8_t g_stage = kUsed;
        uint8_t g_asks = 0; // bits of Ask
        bool g_scanning = false;
        bool g_scanWanted = false;
        // What became of the network typed in last.
        enum class Outcome : uint8_t { None, Trying, Joined, Failed };
        Outcome g_outcome = Outcome::None;
        JoinFailure g_why = JoinFailure::None;
        Until g_help, g_farewell;

        // On the heap only while the access point is up.
        std::unique_ptr<NetList> g_nets;

        struct Join
        {
            String ssid, pass;
        };
        // Written by the web server's callback, taken by tick(); one word.
        Join* volatile g_join = nullptr;

        // The register is fed by the radio's noise, and slowly: read in a tight
        // loop it repeats itself.
        uint32_t hardwareRandom()
        {
            delayMicroseconds(100);
            return RANDOM_REG32;
        }

        void setStage(uint8_t s)
        {
            g_stage = s;
            hal::database().set(kSetup, s);
            hal::storage().flush();
        }

        void showSetup()
        {
            char pass[64 + firstrun::kPasswordLength / firstrun::kGroup];
            firstrun::grouped(pass, accessPointPassword().c_str());
            app::lamp().guide(app::Scene::Setup, wifi::networkName().c_str(), pass);
        }

        void onScan(void* result, STATUS status)
        {
            g_scanning = false;
            if (status != OK || g_nets == nullptr) return;
            g_nets->clear();
            for (auto* it = static_cast<bss_info*>(result); it != nullptr; it = STAILQ_NEXT(it, next))
                g_nets->add(reinterpret_cast<const char*>(it->ssid), it->ssid_len, it->rssi, it->authmode != AUTH_OPEN);
        }

        // Two seconds in which a phone on the access point is hardly served;
        // from loop() only.
        void scan()
        {
            // The station is busy with a network of its own; tick() asks again.
            if (g_scanning || wifi::connecting()) return;
            g_scanWanted = false;
            if (ESP.getFreeHeap() < kScanHeap) return;
            if (g_nets == nullptr) g_nets.reset(new (std::nothrow) NetList());
            if (g_nets == nullptr || !WiFi.enableSTA(true)) return;
            scan_config all{};
            g_scanning = wifi_station_scan(&all, onScan);
        }

        void usePasswordForPanel()
        {
            hal::database().set(kPanelPass, accessPointPassword());
            hal::storage().flush();
            web::applyPassword();
            logInfo(F("Пароль панели сброшен на пароль лампы"));
        }

        const __FlashStringHelper* outcomeName()
        {
            switch (g_outcome)
            {
            case Outcome::Trying: return F("trying");
            case Outcome::Joined: return F("joined");
            case Outcome::Failed:
                return g_why == JoinFailure::Password ? F("password")
                     : g_why == JoinFailure::NotFound ? F("notfound") : F("noanswer");
            default: return F("");
            }
        }
    }

    void choosePassword()
    {
        GyverDBFile& db = hal::database();
        switch (firstrun::judge(hal::storage().nothingSaved(), db.has(kApPass)))
        {
        case firstrun::Lamp::New:
            {
                char made[firstrun::kPasswordLength + 1];
                firstrun::makePassword(made, hardwareRandom);
                const bool own = !firstrun::isPublic(LAMP_AP_PASS) && firstrun::validPassword(LAMP_AP_PASS);
                const char* pass = own ? LAMP_AP_PASS : made;
                db.set(kApPass, pass);
                // Else web::begin() puts the builder's one there.
                if (firstrun::isPublic(LAMP_PANEL_PASS)) db.set(kPanelPass, pass);
                // Now, not in ten seconds: the owner may already be typing it.
                setStage(kWaiting);
                break;
            }
        case firstrun::Lamp::Used:
            {
                // Read before our softAP() call replaces it.
                softap_config conf{};
                char used[65] = {};
                if (wifi_softap_get_config_default(&conf) && conf.authmode != AUTH_OPEN)
                    memcpy(used, conf.password, 64);
                db.set(kApPass, firstrun::keptPassword(used, LAMP_AP_PASS));
                break;
            }
        case firstrun::Lamp::Known: break;
        }
        g_stage = uint8_t(db.get(kSetup).toInt());
    }

    String accessPointPassword() { return hal::database().get(kApPass).toString(); }

    bool pending() { return g_stage == kWaiting; }

    bool needsAccessPoint(uint32_t nowMs) { return g_help.active(nowMs) || g_farewell.active(nowMs); }

    void begin()
    {
        if (hal::countPowerOns() >= kHelpPowerOns)
        {
            // Acted upon: the next five start from one.
            hal::endPowerOns();
            help();
            return;
        }
        if (!pending()) return;
        showSetup();
        g_scanWanted = true;
    }

    void help()
    {
        logInfo(F("WiFi: показываю сеть и пароль лампы"));
        g_help.set(millis(), kHelpMs);
        g_outcome = Outcome::None;
        if (!wifi::accessPointUp()) wifi::openAccessPoint();
        showSetup();
        g_scanWanted = true;
    }

    void onConnected()
    {
        if (!pending() && g_outcome != Outcome::Trying) return;
        g_outcome = Outcome::Joined;
        g_help = Until{};
        g_farewell.set(millis(), kFarewellMs);
        if (g_stage == kWaiting) setStage(kDone);
        app::lamp().guide(app::Scene::Connected, (wifi::networkName() + F(".local")).c_str(),
                          WiFi.localIP().toString().c_str());
    }

    void onFailed(JoinFailure why)
    {
        g_outcome = Outcome::Failed;
        g_why = why;
        app::lamp().guide(why == JoinFailure::Password ? app::Scene::BadPassword
                          : why == JoinFailure::NotFound ? app::Scene::NotFound : app::Scene::NoAnswer);
    }

    void tick(uint32_t nowMs)
    {
        if (nowMs >= kStayedMs) hal::endPowerOns(); // once; after that a comparison

        if (app::lamp().consumeHelp()) help();
        if (g_help.length != 0 && !g_help.active(nowMs))
        {
            g_help = Until{};
            if (!pending()) app::lamp().endGuide();
        }

        const uint8_t asks = g_asks;
        g_asks = 0;
        if (asks & uint8_t(Ask::Scan)) g_scanWanted = true;
        // Only for whoever has just had the lamp in their hands: a guest may know
        // the password of its network.
        if ((asks & uint8_t(Ask::PanelPassword)) && g_help.active(nowMs)) usePasswordForPanel();
        if (asks & uint8_t(Ask::Skip))
        {
            // The access point is the way to the panel from now on.
            if (pending()) setStage(kDone);
            g_help = Until{};
            app::lamp().endGuide();
        }

        if (Join* join = g_join)
        {
            g_join = nullptr;
            g_outcome = Outcome::Trying;
            app::lamp().guide(app::Scene::Connecting);
            wifi::tryNetwork(join->ssid, join->pass);
            delete join;
        }

        if (!wifi::accessPointUp())
        {
            g_scanWanted = false;
            if (!g_scanning) g_nets.reset();
        }
        else if (g_scanWanted) scan();
    }

    bool pageOpen() { return g_stage != kUsed || needsAccessPoint(millis()); }

    bool pageFirst() { return pending() || needsAccessPoint(millis()); }

    void ask(Ask what) { g_asks |= uint8_t(what); }

    bool askJoin(const String& ssid, const String& pass)
    {
        if (g_join != nullptr || ssid.isEmpty() || ssid.length() > 32 || !firstrun::validPassword(pass.c_str())) return false;
        g_join = new (std::nothrow) Join{ssid, pass};
        return g_join != nullptr;
    }

    String stateJson()
    {
        String s;
        s.reserve(256);
        const auto put = [&s](char c) { s += c; };
        const String name = wifi::networkName();
        s += F("{\"lamp\":");
        jsonString(put, name.c_str());
        s += F(",\"outcome\":\"");
        s += outcomeName();
        s += F("\",\"ip\":\"");
        if (wifi::connected()) s += WiFi.localIP().toString();
        // Told only to a phone that has typed this very password to get here.
        const String pass = accessPointPassword();
        s += F("\",\"panel\":");
        if (hal::database().get(kPanelPass).toString() == pass) jsonString(put, pass.c_str());
        else s += F("null");
        s += F(",\"help\":");
        s += g_help.active(millis()) ? '1' : '0';
        s += F(",\"scan\":");
        s += g_scanning || g_scanWanted ? '1' : '0';
        s += F(",\"nets\":");
        if (g_nets != nullptr) g_nets->json(put);
        else s += F("[]");
        s += '}';
        return s;
    }
}
