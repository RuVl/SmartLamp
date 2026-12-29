// MQTT: plain topics in, JSON state out, Home Assistant discovery on connect.
// Protocol reference: docs/mqtt.md.

#include "Mqtt.h"

#include <ArduinoJson.h>
#include <AsyncMqttClient.h>
#include <ESP8266WiFi.h>
#include <atomic>
#include <string.h>

#include "CommandQueue.h"
#include "Config.h"
#include "Log.h"
#include "RoutineText.h"
#include "app/Lamp.h"
#include "core/Registry.h"
#include "hal/Database.h"
#include "hal/Mailbox.h"

namespace net::mqtt
{
    namespace
    {
        constexpr uint32_t kRetryMs = 5000;
        constexpr uint16_t kKeepAliveS = 15;

        AsyncMqttClient client;

        // AsyncMqttClient stores the pointers it is given, not copies. These live as
        // long as the client does - handing it a temporary String's c_str() is how
        // the previous firmware ended up with dangling host and credentials.
        String g_host;
        String g_user;
        String g_pass;
        String g_clientId;
        String g_willTopic;
        String g_prefix; // "lamp/<address>/"
        uint16_t g_port = kMqttDefaultPort;

        uint32_t g_lastAttempt = 0;
        // "Reconnect" on a live connection: disconnect first, connect again as
        // soon as the TCP side reports the close - not after the retry period.
        bool g_reconnectRequested = false;

        // An attempt is under way. AsyncClient learns of its socket only when
        // the broker has answered, so connect() during an attempt opens a second
        // one with the same client id. The broker drops one of them, and what is
        // left calls itself connected with no socket: nothing goes out, and
        // nothing ever ends it. Every attempt ends in onConnect or onDisconnect,
        // after some twenty seconds at the latest; kConnectLostMs is for the one
        // that never started.
        bool g_connecting = false;
        constexpr uint32_t kConnectLostMs = 60000;

        // The attempt may be a little younger than the time tick() was given;
        // the plain difference would call it seven weeks old.
        bool attemptOlderThan(uint32_t ms, uint32_t nowMs)
        {
            return g_lastAttempt - nowMs >= 1000 && nowMs - g_lastAttempt >= ms;
        }
        bool attemptRunning(uint32_t nowMs) { return g_connecting && !attemptOlderThan(kConnectLostMs, nowMs); }

        // AsyncMqttClient fires its callbacks from the TCP stack. They only post
        // what happened here; tick() does the logging, the subscribe and the
        // publishes from loop(), where a String and a full stack are safe.
        hal::Mailbox<AsyncMqttClientDisconnectReason> g_reason;
        hal::Mailbox<bool> g_connected; // an event, not a state: the value is always true
        String g_lastError;

        CommandQueue g_commands;
        std::atomic<uint8_t> g_dropped{0}; // counted in the callback, reported from tick()

        const __FlashStringHelper* reasonText(AsyncMqttClientDisconnectReason r)
        {
            switch (r)
            {
            case AsyncMqttClientDisconnectReason::TCP_DISCONNECTED:
                return F("соединение разорвано - хост недоступен, порт закрыт или брокер молчит");
            case AsyncMqttClientDisconnectReason::MQTT_UNACCEPTABLE_PROTOCOL_VERSION:
                return F("брокер не принимает версию протокола");
            case AsyncMqttClientDisconnectReason::MQTT_IDENTIFIER_REJECTED:
                return F("брокер отверг идентификатор клиента (имя лампы)");
            case AsyncMqttClientDisconnectReason::MQTT_SERVER_UNAVAILABLE:
                return F("брокер недоступен");
            case AsyncMqttClientDisconnectReason::MQTT_MALFORMED_CREDENTIALS:
                return F("неверный формат логина или пароля");
            case AsyncMqttClientDisconnectReason::MQTT_NOT_AUTHORIZED:
                return F("брокер отверг логин или пароль");
            case AsyncMqttClientDisconnectReason::ESP8266_NOT_ENOUGH_SPACE:
                return F("не хватило памяти под пакет");
            case AsyncMqttClientDisconnectReason::TLS_BAD_FINGERPRINT:
                return F("отпечаток TLS не совпал");
            }
            return F("неизвестная причина");
        }

        // ---------------------------------------------------------------- outbound --
        //
        // AsyncMqttClient does not queue: a publish that does not fit the free
        // TCP send buffer (1072 B in all with lwip2-536) is refused on the spot,
        // and the bytes in flight only come back with the broker's ACK. The
        // connect burst (two discovery configs and the state) is larger than
        // that, so every outgoing message is a "due" flag, sent from tick() in
        // order and retried until it fits.
        constexpr uint8_t kDueLight = 1;     // HA light config: one category's effects
        constexpr uint8_t kDueCategory = 2;  // HA select config: the categories
        constexpr uint8_t kDueState = 4;
        constexpr uint8_t kDueForget = 8;    // what is retained and no longer true: forgetOld()
        constexpr uint8_t kDueExtras = 16;   // HA: the small entities, extraConfig()
        constexpr uint8_t kDuePing = 32;     // the beacon, for the paired lamp
        constexpr uint8_t kDueAck = 64;      // and the answer to its beacon
        // Two of these on one bit would send one message for the other.
        static_assert((kDueLight ^ kDueCategory ^ kDueState ^ kDueForget ^ kDueExtras ^ kDuePing ^ kDueAck) == 127);
        constexpr uint32_t kDueRetryMs = 100;
        constexpr uint8_t kDueMaxTries = 30; // ~3 s; then the message is dropped, loudly
        constexpr uint8_t kNoCategory = 0xFF;

        uint8_t g_due = 0;
        uint8_t g_dueTries = 0;
        uint32_t g_dueLastMs = 0;
        // The category whose effects the published light config lists.
        uint8_t g_lightCategory = kNoCategory;
        String g_caller; // who to answer: the last lamp that called
        // The greeting the broker has not confirmed yet; 0 for none. A wave of
        // light says "it has left", so it waits for the PUBACK.
        std::atomic<uint16_t> g_pingId{0};
        std::atomic<bool> g_pingTaken{false};
        uint8_t g_extra = 0; // the next of extraConfig()'s entities to publish
        uint8_t g_forget = 0; // the next message to erase
        // A renamed lamp whose plug was pulled has not left the broker: it
        // publishes the last will of the old address when that connection times
        // out, by when the new one may have erased everything. So once more.
        constexpr uint32_t kWillMs = 2 * kKeepAliveS * 1000; // the broker waits one and a half
        String g_oldAvail;
        uint32_t g_oldAvailMs = 0;

        bool publish(const String& topic, const String& payload, bool retain)
        {
            if (!client.connected()) return false;
            return client.publish(topic.c_str(), 1, retain, payload.c_str(), payload.length()) != 0;
        }

        // Serialised in one allocation of the exact size: no doubling growth.
        String serialize(const JsonDocument& doc)
        {
            String out;
            out.reserve(measureJson(doc));
            serializeJson(doc, out);
            return out;
        }

        void addDevice(JsonDocument& doc)
        {
            doc["~"] = String(F("lamp/")) + lampAddress();
            doc["avty_t"] = F("~/avail");
            JsonObject dev = doc["dev"].to<JsonObject>();
            dev["ids"].to<JsonArray>().add(lampAddress());
            dev["name"] = String(F("SmartLamp ")) + lampName();
            dev["mdl"] = F("SmartLamp v2");
            dev["mf"] = F("RuVl");
        }

        // Home Assistant "default" light schema: separate command topics, one
        // JSON state topic read through templates. Matches docs/mqtt.md exactly.
        //
        // The effect list is that of the current category only. The whole
        // catalogue would not fit the TCP send buffer past ~30 effects, and
        // AsyncMqttClient would drop the config silently; a category is what
        // the web panel shows at a time too. The category select below switches
        // categories, and the config is republished when the category changes.
        //
        // The light config is written by hand, not through a JsonDocument: it is
        // the largest message the lamp sends (a category's effect names), and a
        // document would hold every name twice more - copied out of flash into
        // its pool, then serialised - at the worst moment for the heap. Two
        // passes over the same text: count, then write into one exact
        // allocation.
        uint8_t escapedLength(char c)
        {
            if (c == '"' || c == '\\') return 2;
            return uint8_t(c) < 0x20 ? 6 : 1;
        }

        struct Counter
        {
            size_t n = 0;
            void raw(const __FlashStringHelper* f) { n += strlen_P(reinterpret_cast<PGM_P>(f)); }
            void raw(char) { ++n; }
            // A string's characters, escaped, without the quotes.
            void body(const char* s, bool flash)
            {
                for (char c; (c = flash ? char(pgm_read_byte(s)) : *s) != 0; ++s) n += escapedLength(c);
            }
        };

        struct Writer
        {
            String& out;
            void raw(const __FlashStringHelper* f) { out += f; }
            void raw(char c) { out += c; }
            void body(const char* s, bool flash)
            {
                for (char c; (c = flash ? char(pgm_read_byte(s)) : *s) != 0; ++s)
                {
                    if (escapedLength(c) == 6)
                    {
                        char esc[7];
                        snprintf(esc, sizeof(esc), "\\u%04x", uint8_t(c));
                        out += esc;
                        continue;
                    }
                    if (escapedLength(c) == 2) out += '\\';
                    out += c;
                }
            }
        };

        template <typename Out>
        void quoted(Out& o, const char* s, bool flash)
        {
            o.raw('"');
            o.body(s, flash);
            o.raw('"');
        }

        // The document publishLight() used to build with ArduinoJson, member
        // for member (docs/mqtt.md); tools/memory_budget.py mirrors it.
        template <typename Out>
        void lightConfig(Out& o, core::Category category)
        {
            const char* n = lampName().c_str();
            const char* address = lampAddress().c_str();
            o.raw(F("{\"name\":"));
            quoted(o, n, false);
            o.raw(F(",\"uniq_id\":"));
            quoted(o, address, false);
            o.raw(F(",\"~\":\"lamp/"));
            o.body(address, false);
            o.raw(F("\",\"avty_t\":\"~/avail\",\"dev\":{\"ids\":["));
            quoted(o, address, false);
            o.raw(F("],\"name\":\"SmartLamp "));
            o.body(n, false);
            o.raw(F("\",\"mdl\":\"SmartLamp v2\",\"mf\":\"RuVl\"}"
                    ",\"cmd_t\":\"~/cmd/on\",\"pl_on\":\"1\",\"pl_off\":\"0\",\"stat_t\":\"~/state\""
                    ",\"stat_val_tpl\":\"{{ '1' if value_json.on else '0' }}\""
                    ",\"bri_cmd_t\":\"~/cmd/brightness\",\"bri_scl\":100,\"bri_stat_t\":\"~/state\""
                    ",\"bri_val_tpl\":\"{{ value_json.brightness }}\""
                    ",\"fx_cmd_t\":\"~/cmd/effect\",\"fx_stat_t\":\"~/state\""
                    ",\"fx_val_tpl\":\"{{ value_json.effect }}\",\"fx_list\":["));
            bool first = true;
            for (const core::EffectInfo* e = core::Registry::first(category);
                 e != nullptr && e->category() == category; e = e->next())
            {
                if (!first) o.raw(',');
                first = false;
                quoted(o, reinterpret_cast<const char*>(fs(e->name())), true);
            }
            o.raw(F("]}"));
        }

        bool publishLight(core::Category category)
        {
            Counter count;
            lightConfig(count, category);
            String payload;
            if (!payload.reserve(count.n)) return false;
            Writer w{payload};
            lightConfig(w, category);
            return publish(String(F("homeassistant/light/")) + lampAddress() + F("/config"), payload, true);
        }

        bool publishCategorySelect()
        {
            JsonDocument doc;
            doc["name"] = F("Категория");
            doc["uniq_id"] = lampAddress() + F("-category");
            addDevice(doc);
            doc["cmd_t"] = F("~/cmd/category");
            doc["stat_t"] = F("~/state");
            doc["val_tpl"] = F("{{ value_json.category }}");
            JsonArray list = doc["ops"].to<JsonArray>();
            for (uint8_t i = 0; i < core::kCategoryCount; ++i)
                if (core::Registry::count(core::Category(i)) != 0)
                    list.add(fs(core::categoryName(core::Category(i))));

            return publish(String(F("homeassistant/select/")) + lampAddress() + F("/category/config"), serialize(doc), true);
        }

        // The small entities of the same Home Assistant device, a message each.
        // Another one is a row here; the light config has named the device.
        struct Extra
        {
            const __FlashStringHelper* component;
            const __FlashStringHelper* id;
            const __FlashStringHelper* members; // what is its own in the JSON
        };

        bool extraConfig(uint8_t i, Extra& e)
        {
            switch (i)
            {
            case 0:
                e = {F("button"), F("next"), F("\"name\":\"Следующий эффект\",\"cmd_t\":\"~/cmd/next\"")};
                return true;
            case 1:
                e = {F("button"), F("greet"), F("\"name\":\"Послать привет\",\"cmd_t\":\"~/cmd/beacon\"")};
                return true;
            case 2:
                e = {F("binary_sensor"), F("beacon"),
                     F("\"name\":\"Привет от второй лампы\",\"pl_on\":\"1\",\"pl_off\":\"0\",\"stat_t\":\"~/state\""
                       ",\"val_tpl\":\"{{ '1' if value_json.beacon else '0' }}\"")};
                return true;
            // What the lamp does by itself (core/Routine.h).
            case 3:
                e = {F("number"), F("sleep"),
                     F("\"name\":\"Погаснуть через\",\"cmd_t\":\"~/cmd/sleep\",\"stat_t\":\"~/state\""
                       ",\"val_tpl\":\"{{ value_json.sleep }}\",\"unit_of_meas\":\"min\",\"min\":0,\"max\":240")};
                static_assert(core::Routine::kMaxSleepMinutes == 240);
                return true;
            case 4:
                e = {F("number"), F("quiet"),
                     F("\"name\":\"Тихие часы: не ярче\",\"cmd_t\":\"~/cmd/quiet/limit\",\"stat_t\":\"~/state\""
                       ",\"val_tpl\":\"{{ value_json.quiet.limit }}\",\"unit_of_meas\":\"%\",\"min\":0,\"max\":100")};
                return true;
            case 5: // the words of alarmDays()
                e = {F("select"), F("alarm"),
                     F("\"name\":\"Будильник\",\"cmd_t\":\"~/cmd/alarm/days\",\"stat_t\":\"~/state\""
                       ",\"val_tpl\":\"{{ value_json.alarm.days }}\""
                       ",\"ops\":[\"Выкл\",\"По будням\",\"Каждый день\",\"По выходным\"]")};
                return true;
            case 6:
                e = {F("text"), F("alarm-at"),
                     F("\"name\":\"Разбудить в\",\"cmd_t\":\"~/cmd/alarm/at\",\"stat_t\":\"~/state\""
                       ",\"val_tpl\":\"{{ value_json.alarm.at }}\",\"ptrn\":\"^([01]?[0-9]|2[0-3]):[0-5][0-9]$\"")};
                return true;
            default: return false;
            }
        }

        // Entities of earlier firmware that this one does not have. The broker
        // keeps their descriptions, and Home Assistant would go on showing
        // switches that do nothing. Add at the end: the count is what is saved.
        constexpr uint8_t kGone = 3;

        Extra goneConfig(uint8_t i)
        {
            switch (i)
            {
            case 0: return {F("select"), F("carousel"), nullptr};
            case 1: return {F("switch"), F("shuffle"), nullptr};
            default: return {F("switch"), F("favourite"), nullptr};
            }
        }

        String extraTopic(const Extra& e, const String& address)
        {
            return String(F("homeassistant/")) + e.component + '/' + address + '/' + e.id + F("/config");
        }

        bool publishExtra(const Extra& e)
        {
            const String& address = lampAddress();
            const auto write = [&](auto&& o)
            {
                o.raw(F("{\"uniq_id\":\""));
                o.body(address.c_str(), false);
                o.raw('-');
                o.raw(e.id);
                o.raw(F("\",\"~\":\"lamp/"));
                o.body(address.c_str(), false);
                o.raw(F("\",\"avty_t\":\"~/avail\",\"dev\":{\"ids\":["));
                quoted(o, address.c_str(), false);
                o.raw(F("]},"));
                o.raw(e.members);
                o.raw('}');
            };
            Counter count;
            write(count);
            String payload;
            if (!payload.reserve(count.n)) return false;
            write(Writer{payload});
            return publish(extraTopic(e, address), payload, true);
        }

        String timeText(uint16_t minutes)
        {
            char hhmm[6];
            snprintf_P(hhmm, sizeof(hhmm), PSTR("%02u:%02u"), minutes / 60 % 24, minutes % 60);
            return hhmm;
        }

        bool publishStateNow()
        {
            app::Lamp& lamp = app::lamp();
            const core::EffectInfo* fx = lamp.effect();

            JsonDocument doc;
            // The dawn of the alarm lights a lamp that is off; "off" stops it.
            doc["on"] = lamp.isOn() || lamp.dawn();
            doc["brightness"] = lamp.brightness();
            if (fx != nullptr)
            {
                doc["effect"] = fs(fx->name());
                doc["category"] = fs(core::categoryName(fx->category()));
            }
            doc[F("beacon")] = lamp.beacon().calling();
            doc[F("sleep")] = lamp.sleepLeft();
            const core::QuietHours q = lamp.quietHours();
            JsonObject quiet = doc[F("quiet")].to<JsonObject>();
            quiet[F("limit")] = q.percent;
            quiet[F("from")] = timeText(q.from);
            quiet[F("to")] = timeText(q.to);
            const core::Alarm a = lamp.alarm();
            JsonObject alarm = doc[F("alarm")].to<JsonObject>();
            alarm[F("days")] = alarmDaysText(a.days);
            alarm[F("at")] = timeText(a.at);
            alarm[F("dawn")] = a.dawn;
            alarm[F("brightness")] = a.percent;
            alarm[F("now")] = lamp.dawn();
            JsonObject params = doc["params"].to<JsonObject>();
            // Momentary kinds (a button, a spring joystick) and the text marker
            // have no state to report; the packed kinds go out unsigned.
            lamp.forEachParam([&](core::Param& p)
            {
                if (p.persisted()) params[fs(p.key())] = p.wire();
            });
            doc["fps"] = lamp.fps();
            doc["rssi"] = WiFi.RSSI();

            return publish(topic("state"), serialize(doc), true);
        }

        // A renamed lamp starts anew under another address, while the broker
        // keeps the old messages for ever: Home Assistant would show a second
        // lamp that never answers. An empty retained message erases one. Asked
        // on connecting and not on renaming, when the broker may be away.
        // One by one: together the topics do not fit the TCP send buffer.
        // The entities that are gone come first, and are all there is to erase
        // when the address is the same.
        bool forgetOld()
        {
            const String old = hal::dbString(kMqttAddress);
            for (;; ++g_forget)
            {
                String t;
                Extra e{};
                if (g_forget == kGone)
                {
                    hal::database().set(kMqttGone, int(kGone));
                    if (old == lampAddress()) return true;
                }
                if (g_forget < kGone) t = extraTopic(goneConfig(g_forget), old);
                else switch (g_forget - kGone)
                {
                case 0: t = String(F("homeassistant/light/")) + old + F("/config");
                    break;
                case 1: t = String(F("homeassistant/select/")) + old + F("/category/config");
                    break;
                case 2: t = topicOf(old, "state");
                    break;
                case 3: t = topicOf(old, "avail");
                    break;
                default:
                    if (!extraConfig(uint8_t(g_forget - kGone - 4), e))
                    {
                        hal::database().set(kMqttAddress, lampAddress());
                        g_oldAvail = topicOf(old, "avail");
                        g_oldAvailMs = millis();
                        return true;
                    }
                    t = extraTopic(e, old);
                }
                if (!publish(t, String(), true)) return false;
                g_dueTries = 0;
            }
        }

        void forgetLateWill(uint32_t nowMs)
        {
            if (g_oldAvail.isEmpty() || int32_t(nowMs - g_oldAvailMs) < int32_t(kWillMs)) return;
            if (publish(g_oldAvail, String(), true)) g_oldAvail = String();
        }

        void checkAddress()
        {
            const String old = hal::dbString(kMqttAddress);
            if (old.isEmpty()) hal::database().set(kMqttAddress, lampAddress());
            else if (old != lampAddress()) g_due |= kDueForget;
            if (hal::database().get(kMqttGone).toInt() < kGone) g_due |= kDueForget;
        }

        // Never retained: a greeting is for now, not for the next time the
        // other lamp is switched on. Its text is the sender's address, so the
        // answer finds the way back.
        bool publishPing()
        {
            const String& from = lampAddress();
            const uint16_t id = client.publish(topicOf(pairAddress(), "event/ping").c_str(), 1, false, from.c_str(), from.length());
            if (id != 0) g_pingId.store(id, std::memory_order_relaxed);
            return id != 0;
        }

        void pingFailed(const __FlashStringHelper* why)
        {
            g_due &= uint8_t(~kDuePing);
            g_pingId.store(0, std::memory_order_relaxed);
            app::lamp().beacon().failed(millis());
            logWarn(String(F("MQTT: привет не отправлен: ")) + why);
        }

        // What the lamp has for its pair, and how the last greeting went.
        void tickBeacon()
        {
            if (g_pingTaken.load(std::memory_order_acquire))
            {
                g_pingTaken.store(false, std::memory_order_relaxed);
                g_pingId.store(0, std::memory_order_relaxed);
                app::lamp().beacon().sent(millis());
            }
            switch (app::lamp().takeBeacon())
            {
            case app::BeaconOut::None: break;
            // Kept until there is a connection: late is better than never.
            case app::BeaconOut::Answer: if (!g_caller.isEmpty()) g_due |= kDueAck;
                break;
            case app::BeaconOut::Greeting:
                if (pairAddress().isEmpty()) pingFailed(F("в «Системе» не указана парная лампа"));
                else if (!client.connected()) pingFailed(F("нет связи с сервером"));
                else g_due |= kDuePing;
                break;
            }
        }

        // Sends what is due, in order; stops at the first message that does not
        // fit yet. The light config goes before a state naming an effect from a
        // new category, so Home Assistant never sees an effect it cannot list.
        void sendDue(uint32_t nowMs)
        {
            const core::EffectInfo* fx = app::lamp().effect();
            if (fx != nullptr && uint8_t(fx->category()) != g_lightCategory) g_due |= kDueLight;
            if (g_due == 0 || !client.connected() || nowMs - g_dueLastMs < kDueRetryMs) return;
            g_dueLastMs = nowMs;

            bool sent = true;
            // People are waiting for these two; the rest is housekeeping.
            if (g_due & kDuePing)
            {
                sent = publishPing();
                if (sent) g_due &= uint8_t(~kDuePing);
            }
            if (sent && (g_due & kDueAck))
            {
                sent = publish(topicOf(g_caller, "event/ack"), lampAddress(), false);
                if (sent) g_due &= uint8_t(~kDueAck);
            }
            if (sent && (g_due & kDueForget))
            {
                sent = forgetOld();
                if (sent) g_due &= uint8_t(~kDueForget);
            }
            if (sent && (g_due & kDueLight))
            {
                sent = fx != nullptr && publishLight(fx->category());
                if (sent)
                {
                    g_lightCategory = uint8_t(fx->category());
                    g_due &= uint8_t(~kDueLight);
                }
            }
            if (sent && (g_due & kDueCategory))
            {
                sent = publishCategorySelect();
                if (sent) g_due &= uint8_t(~kDueCategory);
            }
            if (sent && (g_due & kDueState))
            {
                sent = publishStateNow();
                if (sent) g_due &= uint8_t(~kDueState);
            }
            if (sent && (g_due & kDueExtras))
            {
                Extra e{};
                if (!extraConfig(g_extra, e)) g_due &= uint8_t(~kDueExtras);
                else if ((sent = publishExtra(e))) ++g_extra;
            }
            if (sent || ++g_dueTries < kDueMaxTries)
            {
                if (sent) g_dueTries = 0;
                return;
            }

            // Still refused after seconds: either the broker stopped acking or
            // the message can never fit (tools/memory_budget.py checks the
            // light config at build time). Drop it rather than retry forever -
            // but only it: the ones behind it were never tried, and the
            // category config is queued once per connection. The light config
            // is marked as sent so it is not retried until the category changes.
            // Which one: the first of what is due, in the order above.
            if (g_due & kDuePing)
            {
                g_dueTries = 0;
                return pingFailed(F("сервер не принимает сообщения"));
            }
            const uint8_t refused = g_due & kDueAck ? kDueAck
                : g_due & kDueForget ? kDueForget
                : g_due & kDueLight ? kDueLight
                : g_due & kDueCategory ? kDueCategory
                : g_due & kDueState ? kDueState : kDueExtras;
            logWarn(String(F("MQTT: сообщение не помещается в буфер TCP, пропущено (")) + refused + ')');
            if (refused == kDueLight && fx != nullptr) g_lightCategory = uint8_t(fx->category());
            if (refused == kDueExtras) ++g_extra; // only this one of them
            else g_due &= uint8_t(~refused);
            g_dueTries = 0;
        }

        // ----------------------------------------------------------------- inbound --

        // cmd/quiet/limit 0..100, 0 for none; cmd/quiet/from, cmd/quiet/to "23:00".
        bool quietCommand(const char* field, const String& value)
        {
            core::QuietHours q = app::lamp().quietHours();
            if (strcmp_P(field, PSTR("limit")) == 0) q.percent = uint8_t(constrain(value.toInt(), 0, 100));
            else if (strcmp_P(field, PSTR("from")) == 0 && core::parseTime(value.c_str(), q.from)) {}
            else if (strcmp_P(field, PSTR("to")) == 0 && core::parseTime(value.c_str(), q.to)) {}
            else return false;
            app::lamp().setQuietHours(q);
            return true;
        }

        // cmd/alarm/days by name, cmd/alarm/at "7:00", cmd/alarm/dawn in minutes,
        // cmd/alarm/brightness in percent.
        bool alarmCommand(const char* field, const String& value)
        {
            core::Alarm a = app::lamp().alarm();
            if (strcmp_P(field, PSTR("days")) == 0)
            {
                uint8_t i = 0;
                while (i < 4 && alarmDaysText(i) != value) ++i;
                if (i == 4) return false;
                a.days = core::Alarm::Days(i);
            }
            else if (strcmp_P(field, PSTR("at")) == 0 && core::parseTime(value.c_str(), a.at)) {}
            else if (strcmp_P(field, PSTR("dawn")) == 0) a.dawn = uint8_t(constrain(value.toInt(), 1, 60));
            else if (strcmp_P(field, PSTR("brightness")) == 0) a.percent = uint8_t(constrain(value.toInt(), 1, 100));
            else return false;
            app::lamp().setAlarm(a);
            return true;
        }

        void handleCommand(const char* cmd, const String& value)
        {
            app::Lamp& lamp = app::lamp();
            // The name stays in flash; a plain literal would sit in RAM.
            const auto is = [cmd](PGM_P name) { return strcmp_P(cmd, name) == 0; };

            if (strcmp(cmd, "on") == 0)
            {
                lamp.setPower(value == "1" || value.equalsIgnoreCase("on") || value.equalsIgnoreCase("true"));
            }
            else if (strcmp(cmd, "brightness") == 0)
            {
                lamp.setBrightness(uint8_t(constrain(value.toInt(), 0, 100)));
            }
            else if (strcmp_P(cmd, PSTR("sleep")) == 0)
            {
                lamp.sleep(uint8_t(constrain(value.toInt(), 0, core::Routine::kMaxSleepMinutes)));
            }
            else if (strncmp_P(cmd, PSTR("quiet/"), 6) == 0)
            {
                if (!quietCommand(cmd + 6, value))
                    logWarn(String(F("MQTT: неверная команда ")) + cmd + '=' + value);
            }
            else if (strncmp_P(cmd, PSTR("alarm/"), 6) == 0)
            {
                if (!alarmCommand(cmd + 6, value))
                    logWarn(String(F("MQTT: неверная команда ")) + cmd + '=' + value);
            }
            else if (strcmp(cmd, "effect") == 0)
            {
                if (!lamp.selectEffect(value.c_str()))
                    logWarn(String(F("MQTT: неизвестный эффект ")) + value);
            }
            else if (strcmp(cmd, "category") == 0)
            {
                if (!lamp.selectCategory(value.c_str()))
                    logWarn(String(F("MQTT: неизвестная категория ")) + value);
            }
            else if (is(PSTR("event/ping")))
            {
                // Other firmware may send no name; then it is our pair.
                const bool named = !value.isEmpty() && value.indexOf('/') < 0 && value.indexOf('+') < 0 && value.indexOf('#') < 0;
                g_caller = named ? value : pairAddress();
                lamp.beacon().call(millis());
            }
            else if (is(PSTR("event/ack"))) lamp.beacon().seen(millis());
            else if (is(PSTR("beacon"))) lamp.pressBeacon();
            else if (is(PSTR("next"))) lamp.nextEffect();
            else if (strncmp(cmd, "param/", 6) == 0)
            {
                // A number, "#ff8000", "20..80", "30,-50"; any payload presses a
                // button. The text slot is not reachable over MQTT (yet).
                if (!lamp.setParam(cmd + 6, value.c_str()))
                    logWarn(String(F("MQTT: неизвестный параметр или значение ")) + (cmd + 6) + '=' + value);
            }
            else
            {
                logWarn(String(F("MQTT: неизвестная команда ")) + cmd);
            }
        }

        void onMessage(char* topic, char* payload, AsyncMqttClientMessageProperties properties,
                       size_t len, size_t index, size_t total)
        {
            // Commands are short; anything fragmented or oversized is not one.
            if (index != 0 || total != len || len >= sizeof(Command::value)) return;
            if (strncmp(topic, g_prefix.c_str(), g_prefix.length()) != 0) return;
            // "cmd/on" is queued as "on", "event/ping" as it is.
            const char* suffix = topic + g_prefix.length();
            if (strncmp_P(suffix, PSTR("cmd/"), 4) == 0) suffix += 4;
            else if (properties.retain) return; // an event of the past
            // Neither is a press of a button a setting: the broker would repeat
            // it at every connection, in the middle of the night too.
            if (properties.retain && (strcmp_P(suffix, PSTR("next")) == 0 || strcmp_P(suffix, PSTR("beacon")) == 0 ||
                                      strcmp_P(suffix, PSTR("sleep")) == 0))
                return;
            if (strlen(suffix) >= sizeof(Command::topic)) return;

            if (g_commands.push(suffix, payload, len)) return;
            // full: loop() is behind
            g_dropped.store(uint8_t(g_dropped.load(std::memory_order_relaxed) + 1), std::memory_order_relaxed);
        }

        void drainCommands()
        {
            const uint8_t dropped = g_dropped.load(std::memory_order_relaxed);
            if (dropped != 0)
            {
                g_dropped.store(0, std::memory_order_relaxed);
                logWarn(String(F("MQTT: очередь команд переполнена, потеряно ")) + dropped);
            }
            for (Command c; g_commands.pop(c);)
            {
                String value(c.value);
                value.trim();
                handleCommand(c.topic, value);
            }
        }

        void onPublished(uint16_t id)
        {
            if (id != 0 && id == g_pingId.load(std::memory_order_relaxed)) g_pingTaken.store(true, std::memory_order_release);
        }

        void onConnect(bool) { g_connected.set(true); }

        void onDisconnect(AsyncMqttClientDisconnectReason reason) { g_reason.set(reason); }
    }

    // ------------------------------------------------------------------ public --

    void begin()
    {
        GyverDBFile& db = hal::database();
        db.init(kMqttHost, "");
        db.init(kMqttPort, kMqttDefaultPort);
        repairPort();
        db.init(kMqttUser, "");
        db.init(kMqttPass, "");

        // Built once: the callback reads it from the SDK's sys context, and a
        // reassignment from loop() under its feet would be a race. A renamed
        // lamp restarts.
        g_prefix = topic("");

        client.onConnect(onConnect);
        client.onDisconnect(onDisconnect);
        client.onMessage(onMessage);
        client.onPublish(onPublished);
        client.setKeepAlive(kKeepAliveS);
    }

    void repairPort()
    {
        GyverDBFile& db = hal::database();
        const int32_t stored = db.get(kMqttPort).toInt();
        if (mqttPort(stored) != stored) db.set(kMqttPort, int(mqttPort(stored)));
    }

    // Straight from the database, so a host typed into the panel counts at
    // once: the retry in tick() dials it and the status pixel turns magenta
    // without a button. length() on the entry is a view, no allocation.
    bool configured() { return hal::database().get(kMqttHost).length() != 0; }

    // Without MQTT's goodbye: then the broker publishes the last will at once,
    // "offline", and has nothing left to publish half a minute later under an
    // address the lamp may no longer have.
    void leave()
    {
        if (client.connected()) client.disconnect(true);
    }

    void reconnect()
    {
        GyverDBFile& db = hal::database();
        g_host = hal::dbString(kMqttHost);
        if (g_host.isEmpty())
        {
            g_lastError = F("сервер не задан");
            logInfo(F("MQTT: сервер не задан"));
            if (client.connected()) client.disconnect(); // an erased server means hang up
            return;
        }
        if (WiFi.status() != WL_CONNECTED)
        {
            g_lastError = F("нет WiFi");
            logWarn(F("MQTT: нет WiFi, подключусь после сети"));
            return;
        }

        if (attemptRunning(millis()))
        {
            // Finished from tick(). Not a word changed in g_user and g_pass
            // before that: the client reads them when the broker answers.
            g_reconnectRequested = true;
            return;
        }

        g_port = mqttPort(db.get(kMqttPort).toInt());
        g_user = db.get(kMqttUser).toString();
        g_pass = db.get(kMqttPass).toString();
        g_clientId = lampAddress();
        g_willTopic = topic("avail");

        if (client.connected())
        {
            // connect() on a connected client is a no-op in AsyncMqttClient, and
            // the TCP close is asynchronous: ask for it and finish from tick().
            g_reconnectRequested = true;
            logInfo(F("MQTT: переподключаюсь"));
            client.disconnect();
            return;
        }

        client.setServer(g_host.c_str(), g_port);
        client.setClientId(g_clientId.c_str());
        // Null rather than skipped: the client keeps what it was given before,
        // and an erased login would go on being used until a restart.
        const bool anonymous = g_user.isEmpty();
        client.setCredentials(anonymous ? nullptr : g_user.c_str(), anonymous ? nullptr : g_pass.c_str());
        client.setWill(g_willTopic.c_str(), 1, true, "offline");

        logInfo(String(F("MQTT: подключаюсь к ")) + g_host + ':' + g_port);
        g_lastError = "";
        g_lastAttempt = millis();
        g_connecting = true;
        client.connect();
    }

    void tick(uint32_t nowMs)
    {
        AsyncMqttClientDisconnectReason reason{};
        bool again = false;
        if (g_reason.take(reason))
        {
            g_connecting = false;
            g_lastError = String(reasonText(reason)) + F(" [") + int(reason) + ']';
            logWarn(String(F("MQTT: отключено: ")) + g_lastError);
            if ((g_due & kDuePing) != 0 || g_pingId.load(std::memory_order_relaxed) != 0) pingFailed(F("связь оборвалась"));
            if (g_reconnectRequested)
            {
                g_reconnectRequested = false;
                again = true; // on this very tick
            }
        }

        bool connectedNow = false;
        if (g_connected.take(connectedNow)) g_connecting = false;
        if (connectedNow && client.connected() && (g_reconnectRequested || g_host.isEmpty()))
        {
            client.disconnect(); // the settings changed during the attempt
        }
        else if (connectedNow && client.connected())
        {
            logInfo(F("MQTT: подключено"));
            client.subscribe((g_prefix + F("cmd/#")).c_str(), 1);
            client.subscribe((g_prefix + F("event/#")).c_str(), 1);
            publish(topic("avail"), F("online"), true);
            g_lightCategory = kNoCategory;
            g_due = (g_due & kDueAck) | kDueLight | kDueCategory | kDueState | kDueExtras;
            g_extra = 0;
            g_forget = 0;
            checkAddress();
            g_dueTries = 0;
        }

        drainCommands();
        tickBeacon();
        sendDue(nowMs);
        forgetLateWill(nowMs);
        if (!client.connected() && configured() && WiFi.status() == WL_CONNECTED &&
            (again || (!attemptRunning(nowMs) && attemptOlderThan(kRetryMs, nowMs))))
        {
            reconnect();
        }
    }

    bool connected() { return client.connected(); }

    String status()
    {
        if (client.connected()) return String(F("подключено к ")) + g_host + ':' + g_port + F(", топики lamp/") + lampAddress() + '/';
        if (!configured()) return F("сервер не задан");
        String s = F("не подключено");
        if (!g_lastError.isEmpty()) s += String(F(" · ")) + g_lastError;
        return s;
    }

    void publishState()
    {
        if (client.connected()) g_due |= kDueState;
    }
}
