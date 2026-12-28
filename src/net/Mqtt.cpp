// MQTT: plain topics in, JSON state out, Home Assistant discovery on connect.
// Protocol reference: docs/mqtt.md.

#include "Mqtt.h"

#include <ArduinoJson.h>
#include <AsyncMqttClient.h>
#include <ESP8266WiFi.h>
#include <atomic>
#include <string.h>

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
        String g_cmdPrefix;
        uint16_t g_port = 1883;

        uint32_t g_lastAttempt = 0;
        // "Reconnect" on a live connection: disconnect first, connect again as
        // soon as the TCP side reports the close - not after the retry period.
        bool g_reconnectRequested = false;

        // AsyncMqttClient fires its callbacks from the TCP stack. They only post
        // what happened here; tick() does the logging, the subscribe and the
        // publishes from loop(), where a String and a full stack are safe.
        hal::Mailbox<AsyncMqttClientDisconnectReason> g_reason;
        hal::Mailbox<bool> g_connected; // an event, not a state: the value is always true
        String g_lastError;

        // Inbound commands wait here for tick(). Fixed slots, not Strings: the
        // callback must not allocate, and a command is a topic suffix plus a
        // short value.
        // Single producer (the callback), single consumer (tick()), so the two
        // indices need no lock: each is written by one side only.
        struct Command
        {
            char topic[32];
            char value[64];
        };
        // One slot stays empty, so this holds 7: Home Assistant sends on +
        // brightness + effect in one burst, and retained commands arrive in one
        // segment on subscribe.
        constexpr uint8_t kQueueSize = 8;
        Command g_queue[kQueueSize];
        std::atomic<uint8_t> g_queueHead{0};
        std::atomic<uint8_t> g_queueTail{0};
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
        constexpr uint8_t kDueNight = 8;     // HA configs of what the lamp does by itself (publishNight)
        constexpr uint32_t kDueRetryMs = 100;
        constexpr uint8_t kDueMaxTries = 30; // ~3 s; then the message is dropped, loudly
        constexpr uint8_t kNoCategory = 0xFF;

        uint8_t g_due = 0;
        uint8_t g_dueTries = 0;
        uint32_t g_dueLastMs = 0;
        uint8_t g_nightNext = 0; // which of the kDueNight configs is next
        // The category whose effects the published light config lists.
        uint8_t g_lightCategory = kNoCategory;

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

        void addDevice(JsonDocument& doc, const String& name)
        {
            doc["~"] = String(F("lamp/")) + name;
            doc["avty_t"] = F("~/avail");
            JsonObject dev = doc["dev"].to<JsonObject>();
            dev["ids"].to<JsonArray>().add(name);
            dev["name"] = String(F("SmartLamp ")) + name;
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
        void lightConfig(Out& o, const String& name, core::Category category)
        {
            const char* n = name.c_str();
            o.raw(F("{\"name\":"));
            quoted(o, n, false);
            o.raw(F(",\"uniq_id\":"));
            quoted(o, n, false);
            o.raw(F(",\"~\":\"lamp/"));
            o.body(n, false);
            o.raw(F("\",\"avty_t\":\"~/avail\",\"dev\":{\"ids\":["));
            quoted(o, n, false);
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
            const String& name = lampName();
            Counter count;
            lightConfig(count, name, category);
            String payload;
            if (!payload.reserve(count.n)) return false;
            Writer w{payload};
            lightConfig(w, name, category);
            return publish(String(F("homeassistant/light/")) + name + F("/config"), payload, true);
        }

        bool publishCategorySelect()
        {
            JsonDocument doc;
            const String& name = lampName();
            doc["name"] = F("Категория");
            doc["uniq_id"] = name + F("-category");
            addDevice(doc, name);
            doc["cmd_t"] = F("~/cmd/category");
            doc["stat_t"] = F("~/state");
            doc["val_tpl"] = F("{{ value_json.category }}");
            JsonArray list = doc["ops"].to<JsonArray>();
            for (uint8_t i = 0; i < core::kCategoryCount; ++i)
                if (core::Registry::count(core::Category(i)) != 0)
                    list.add(fs(core::categoryName(core::Category(i))));

            return publish(String(F("homeassistant/select/")) + name + F("/category/config"), serialize(doc), true);
        }

        // One Home Assistant entity each for the sleep timer and what else
        // Routine.h holds; one message at a time, like everything here.
        constexpr uint8_t kNightConfigs = 4;

        bool publishNight(uint8_t which)
        {
            JsonDocument doc;
            const String& name = lampName();
            const __FlashStringHelper* component = nullptr;
            const __FlashStringHelper* id = nullptr;
            switch (which)
            {
            case 0:
                component = F("number");
                id = F("quiet");
                doc["name"] = F("Тихие часы: не ярче");
                doc["cmd_t"] = F("~/cmd/quiet/limit");
                doc["val_tpl"] = F("{{ value_json.quiet.limit }}");
                doc[F("unit_of_meas")] = F("%");
                doc[F("min")] = 0;
                doc[F("max")] = 100;
                break;
            case 1:
                {
                    component = F("select");
                    id = F("alarm");
                    doc["name"] = F("Будильник");
                    doc["cmd_t"] = F("~/cmd/alarm/days");
                    doc["val_tpl"] = F("{{ value_json.alarm.days }}");
                    JsonArray list = doc["ops"].to<JsonArray>();
                    for (uint8_t i = 0; i < 4; ++i) list.add(alarmDaysText(i));
                    break;
                }
            case 2:
                component = F("text");
                id = F("alarm-at");
                doc["name"] = F("Разбудить в");
                doc["cmd_t"] = F("~/cmd/alarm/at");
                doc["val_tpl"] = F("{{ value_json.alarm.at }}");
                doc[F("ptrn")] = F("^([01]?\\d|2[0-3]):[0-5]\\d$");
                break;
            default:
                component = F("number");
                id = F("sleep");
                doc["name"] = F("Погаснуть через");
                doc["cmd_t"] = F("~/cmd/sleep");
                doc["val_tpl"] = F("{{ value_json.sleep }}");
                doc[F("unit_of_meas")] = F("min");
                doc[F("min")] = 0;
                doc[F("max")] = core::Routine::kMaxSleepMinutes;
                break;
            }
            doc["uniq_id"] = name + '-' + id;
            doc["stat_t"] = F("~/state");
            addDevice(doc, name);
            return publish(String(F("homeassistant/")) + component + '/' + name + '/' + id + F("/config"),
                           serialize(doc), true);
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
            doc["sleep"] = lamp.sleepLeft();
            const core::QuietHours q = lamp.quietHours();
            JsonObject quiet = doc["quiet"].to<JsonObject>();
            quiet["limit"] = q.percent;
            quiet["from"] = timeText(q.from);
            quiet["to"] = timeText(q.to);
            const core::Alarm a = lamp.alarm();
            JsonObject alarm = doc["alarm"].to<JsonObject>();
            alarm["days"] = alarmDaysText(a.days);
            alarm["at"] = timeText(a.at);
            alarm["dawn"] = a.dawn;
            alarm["brightness"] = a.percent;
            alarm["now"] = lamp.dawn();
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
            if (g_due & kDueLight)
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
            if (sent && (g_due & kDueNight))
            {
                sent = publishNight(g_nightNext);
                if (sent && ++g_nightNext >= kNightConfigs) g_due &= uint8_t(~kDueNight);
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
            const uint8_t refused = g_due & kDueLight      ? kDueLight
                                    : g_due & kDueCategory ? kDueCategory
                                    : g_due & kDueState    ? kDueState
                                                           : kDueNight;
            logWarn(String(F("MQTT: сообщение не помещается в буфер TCP, пропущено (")) + refused + ')');
            if (refused == kDueLight && fx != nullptr) g_lightCategory = uint8_t(fx->category());
            g_due &= uint8_t(~refused);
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

        void onMessage(char* topic, char* payload, AsyncMqttClientMessageProperties,
                       size_t len, size_t index, size_t total)
        {
            // Commands are short; anything fragmented or oversized is not one.
            if (index != 0 || total != len || len >= sizeof(Command::value)) return;
            if (strncmp(topic, g_cmdPrefix.c_str(), g_cmdPrefix.length()) != 0) return;
            const char* suffix = topic + g_cmdPrefix.length();
            if (strlen(suffix) >= sizeof(Command::topic)) return;

            const uint8_t head = g_queueHead.load(std::memory_order_relaxed);
            const uint8_t next = uint8_t((head + 1) % kQueueSize);
            if (next == g_queueTail.load(std::memory_order_acquire))
            {
                g_dropped.store(uint8_t(g_dropped.load(std::memory_order_relaxed) + 1), std::memory_order_relaxed);
                return; // full: loop() is behind
            }

            Command& c = g_queue[head];
            strcpy(c.topic, suffix);
            memcpy(c.value, payload, len);
            c.value[len] = '\0';
            g_queueHead.store(next, std::memory_order_release);
        }

        void drainCommands()
        {
            const uint8_t dropped = g_dropped.load(std::memory_order_relaxed);
            if (dropped != 0)
            {
                g_dropped.store(0, std::memory_order_relaxed);
                logWarn(String(F("MQTT: очередь команд переполнена, потеряно ")) + dropped);
            }
            uint8_t tail = g_queueTail.load(std::memory_order_relaxed);
            while (tail != g_queueHead.load(std::memory_order_acquire))
            {
                Command& c = g_queue[tail];
                String value(c.value);
                value.trim();
                handleCommand(c.topic, value);
                tail = uint8_t((tail + 1) % kQueueSize);
                g_queueTail.store(tail, std::memory_order_release);
            }
        }

        void onConnect(bool) { g_connected.set(true); }

        void onDisconnect(AsyncMqttClientDisconnectReason reason) { g_reason.set(reason); }
    }

    // ------------------------------------------------------------------ public --

    void begin()
    {
        GyverDBFile& db = hal::database();
        db.init(kMqttHost, "");
        db.init(kMqttPort, 1883);
        db.init(kMqttUser, "");
        db.init(kMqttPass, "");

        // Built once: the callback reads it from the SDK's sys context, and a
        // reassignment from loop() under its feet would be a race. A renamed
        // lamp restarts.
        g_cmdPrefix = topic("cmd/");

        client.onConnect(onConnect);
        client.onDisconnect(onDisconnect);
        client.onMessage(onMessage);
        client.setKeepAlive(kKeepAliveS);
    }

    // Straight from the database, so a host typed into the panel counts at
    // once: the retry in tick() dials it and the status pixel turns magenta
    // without a button. length() on the entry is a view, no allocation.
    bool configured() { return hal::database().get(kMqttHost).length() != 0; }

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

        g_port = uint16_t(db.get(kMqttPort).toInt());
        g_user = db.get(kMqttUser).toString();
        g_pass = db.get(kMqttPass).toString();
        g_clientId = lampName();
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
        if (!g_user.isEmpty()) client.setCredentials(g_user.c_str(), g_pass.c_str());
        client.setWill(g_willTopic.c_str(), 1, true, "offline");

        logInfo(String(F("MQTT: подключаюсь к ")) + g_host + ':' + g_port);
        g_lastError = "";
        g_lastAttempt = millis();
        client.connect();
    }

    void tick(uint32_t nowMs)
    {
        AsyncMqttClientDisconnectReason reason{};
        if (g_reason.take(reason))
        {
            g_lastError = String(reasonText(reason)) + F(" [") + int(reason) + ']';
            logWarn(String(F("MQTT: отключено: ")) + g_lastError);
            if (g_reconnectRequested)
            {
                g_reconnectRequested = false;
                g_lastAttempt = 0; // reconnect on this very tick
            }
        }

        bool connectedNow = false;
        if (g_connected.take(connectedNow) && client.connected())
        {
            logInfo(F("MQTT: подключено"));
            client.subscribe((g_cmdPrefix + '#').c_str(), 1);
            publish(topic("avail"), F("online"), true);
            g_lightCategory = kNoCategory;
            g_due = kDueLight | kDueCategory | kDueState | kDueNight;
            g_nightNext = 0;
            g_dueTries = 0;
        }

        drainCommands();
        sendDue(nowMs);
        if (!client.connected() && configured() && WiFi.status() == WL_CONNECTED &&
            nowMs - g_lastAttempt >= kRetryMs)
        {
            reconnect();
        }
    }

    bool connected() { return client.connected(); }

    String status()
    {
        if (client.connected()) return String(F("подключено к ")) + g_host + ':' + g_port;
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
