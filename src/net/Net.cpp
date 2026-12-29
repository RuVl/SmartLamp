#include "Net.h"

#include <Arduino.h>

#include "Config.h"
#include "Log.h"
#include "MemLog.h"
#include "Mqtt.h"
#include "Ota.h"
#include "RawFrame.h"
#include "SelfUpdate.h"
#include "Setup.h"
#include "UpdateGuard.h"
#include "WebUi.h"
#include "Wifi.h"
#include "app/Lamp.h"
#include "modules/Store.h"
#include "rollback/Rollback.h"

namespace net
{
    namespace
    {
        // In the master's page and twice in every push, so a byte here is five of
        // the heap at its worst (tools/memory_budget.py): 768 holds a dozen lines.
        constexpr size_t kLogBytes = 768;
        sets::Logger g_log(kLogBytes);
        bool g_logDirty = false;

        // A frame is 16 ms; anything that holds loop() much longer freezes the
        // matrix. The line lands right after whatever was logged last, which
        // usually names the culprit. One line per ten seconds is enough.
        constexpr uint32_t kStallMs = 100;
        constexpr uint32_t kStallLogGapMs = 10000;
        uint32_t g_lastLoopMs = 0;
        uint32_t g_lastStallLogMs = 0;

        void watchStall(uint32_t nowMs)
        {
            const uint32_t gap = nowMs - g_lastLoopMs;
            const bool first = g_lastLoopMs == 0;
            g_lastLoopMs = nowMs;
            if (first || gap < kStallMs) return;
#ifdef LAMP_MODULES
            if (update::working()) return; // it renders while it holds loop()
#endif
            if (g_lastStallLogMs != 0 && nowMs - g_lastStallLogMs < kStallLogGapMs) return;
            g_lastStallLogMs = nowMs;
            logWarn(String(F("цикл стоял ")) + gap + F(" мс"));
        }

        // Well past the ~2.5 ms an effect is meant to take of the 16.7 ms
        // frame (docs/writing-effects.md): worth a line, so a slow effect is
        // found in the log rather than by a sluggish panel. Once per spell:
        // again only after it drops below half, or for another effect.
        constexpr uint16_t kSlowRenderUs = 6000;
        const core::EffectInfo* g_slowEffect = nullptr;

        void watchRenderCost()
        {
            app::Lamp& lamp = app::lamp();
            if (lamp.dawn() || lamp.occupied()) return; // the frame is not the effect's
            const app::RenderCost cost = lamp.renderCost();
            if (!cost.settled()) return;
            if (cost.avgUs < kSlowRenderUs / 2) g_slowEffect = nullptr;
            if (cost.avgUs <= kSlowRenderUs || lamp.effect() == g_slowEffect) return;
            g_slowEffect = lamp.effect();
            logWarn(String(F("эффект «")) + fs(g_slowEffect->name()) + F("» рисует кадр ") + msText(cost.avgUs) +
                    F(" мс (макс ") + msText(cost.maxUs) + F(")"));
        }

        void append(const String& prefix, const String& s)
        {
            g_log.print(prefix);
            g_log.println(s);
            Serial.println(s);
            g_logDirty = true;
        }

        // One place decides what the corner pixel shows.
        void updateStatus()
        {
            app::Lamp& lamp = app::lamp();
            if (ota::active()) return; // OTA sets its own status and owns it until reboot
#ifdef LAMP_MODULES
            if (update::light()) return; // MQTT is away on purpose
#endif

            app::Status s = app::Status::Ok;
            if (!wifi::connected())
            {
                s = wifi::accessPointUp() ? app::Status::AccessPoint : app::Status::NoWifi;
            }
            else if (mqtt::configured() && !mqtt::connected())
            {
                s = app::Status::NoBroker;
            }
            lamp.setStatus(s);
        }
    }

    sets::Logger& log() { return g_log; }
    void logInfo(const String& s) { append(sets::Logger::info(), s); }
    void logWarn(const String& s) { append(sets::Logger::warn(), s); }
    void logError(const String& s) { append(sets::Logger::error(), s); }

    String msText(uint32_t us)
    {
        const uint32_t tenths = (us + 50) / 100;
        String s(tenths / 10);
        s += ',';
        s += char('0' + tenths % 10);
        return s;
    }

    void restart()
    {
        mqtt::leave();
        delay(100); // the closing packet leaves the radio
        // With an uploaded image staged this takes seconds, and the effect goes
        // on. Without a copy the upload still counts: whoever sends a file by
        // hand has it to send again.
        rollback::beforeRestart([] { app::lamp().render(millis()); });
#ifdef LAMP_MODULES
        modules::restarting();
#endif
        ESP.restart();
        for (;;) delay(100); // it takes a moment, and loop() must not dial again in it
    }

    void begin()
    {
        refreshNames();
        logInfo(String(F("Лампа ")) + lampName() + F(", адрес ") + lampAddress());
        switch (rollback::state())
        {
        case rollback::State::Trial: logInfo(F("Новая прошивка на испытании")); break;
        case rollback::State::Returned: logWarn(F("Новая прошивка не заработала, вернулась прежняя")); break;
        case rollback::State::Settled: break;
        }

        // Order matters: WiFi sets the radio mode the panel's server needs,
        // and OTA registers its callbacks before WiFi can call start() on it.
        update_guard::begin();
        ota::begin();
        wifi::begin();
        web::begin();
        mqtt::begin();
        rawframe::begin();
        setup::begin();
#ifdef LAMP_MODULES
        update::begin();
#endif
    }

    void tick(uint32_t nowMs)
    {
        watchStall(nowMs);
        wifi::tick();
        setup::tick(nowMs);
#ifdef LAMP_MODULES
        update::tick(nowMs);
        if (!update::light())
#endif
        {
            web::tick();
            mqtt::tick(nowMs);
        }
        ota::tick();
        rawframe::tick(nowMs);

        updateStatus();
        watchRenderCost();
        memlog::tick(nowMs);
#ifdef LAMP_MODULES
        modules::tick(nowMs);
#endif
        const bool trial = rollback::state() == rollback::State::Trial;
        rollback::tick(nowMs, wifi::connected() || !wifi::configured());
        if (trial && rollback::state() == rollback::State::Settled) logInfo(F("Новая прошивка прошла испытание"));

        // The panel is not pushed to: its widgets are bound to the database and
        // Settings syncs them itself. MQTT is the only subscriber to changes.
        if (app::lamp().consumeChanged()) mqtt::publishState();
        if (g_logDirty && web::pushLog()) g_logDirty = false;
    }
}
