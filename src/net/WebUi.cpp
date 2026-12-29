// The settings panel, on GyverLibs Settings.
//
// Every widget binds to a database key - the lamp's own state, the effect
// parameters, WiFi and MQTT alike. Settings then keeps open panels in sync
// through its own rate-limited update channel, and the code only reacts when
// a widget reports a change. The few unsolicited pushes that do originate here
// (the log, a rebuild after an effect change) share one throttle. Settings
// sends updater() and reload() at once, and the server only caps each client's
// queue: unthrottled, the log alone (ten lines a second on the bench) left
// 4-7 KB of heap with three panels open, and the server dropped connections.
// (The throttle came in against crashes in AsyncWebSocketClient::_onAck on the
// esphome fork, most likely the frame-header heap corruption that SettingsWs.h
// describes; the current server ran 10 minutes unthrottled without one.)
//
// The parameter sliders are generated from the active effect's Param list, so
// a new effect appears in the panel with no UI code at all.

#include "WebUi.h"

#include "SettingsWs.h"
#include "RoutineMenu.h"
#include "SetupRoutes.h"
#ifdef LAMP_MODULES
#include "ModuleRoutes.h"
#include "StorePage.h"
#endif

#include "Config.h"
#include "Log.h"
#include "MemLog.h"
#include "Mqtt.h"
#include "SelfUpdate.h"
#include "Wifi.h"
#include "app/Keys.h"
#include "app/Lamp.h"
#include "core/Env.h"
#include "core/Registry.h"
#include "hal/Clock.h"
#include "hal/Database.h"
#include "hal/PowerOns.h"
#include "hal/Storage.h"
#include "rollback/Rollback.h"

namespace net::web
{
    namespace
    {
        // A slider is echoed to the lamp no more often than this. 250 ms is what the
        // previous firmware settled on after crashes at higher rates.
        constexpr uint16_t kSliderThrottleMs = 250;
        constexpr uint32_t kLogPushMs = 1000;
        // Minimum gap between any two pushes we start from loop().
        constexpr uint32_t kPushGapMs = 250;

        SettingsWs settings("SmartLamp", &hal::database());

        // The category and effect Selects are bound to these, not to the
        // database: their value is a position in a list built for one page.
        uint8_t g_uiCategory = 0;
        uint8_t g_uiEffect = 0;
        uint8_t g_uiZone = 0;

        // The journal, the memory and the cost of a frame: for whoever builds
        // or mends lamps. To everyone else they look like something gone wrong,
        // so they are a page of their own, on demand, until the restart. The bench firmware
        // reads its figures off the page (tools/stress) and starts with them.
#ifdef LAMP_MEMLOG
        bool g_service = true;
#else
        bool g_service = false;
#endif

        // The UTC offsets in use somewhere, in quarter hours, west to east.
        // The panel offers these; the lamp stores minutes, so the list can grow
        // without touching saved settings. In flash: indexed at run time.
        const int8_t kZoneQuarters[] PROGMEM = {
            -48, -44, -40, -38, -36, -32, -28, -24, -20, -16, -14, -12, -8, -4, 0,
            4, 8, 12, 14, 16, 18, 20, 22, 23, 24, 26, 28, 32, 35, 36, 38, 40, 42, 44, 48, 51, 52, 56
        };
        constexpr uint8_t kZoneCount = sizeof(kZoneQuarters);

        int16_t zoneMinutes(uint8_t i) { return int16_t(int8_t(pgm_read_byte(&kZoneQuarters[i])) * 15); }

        // "+5:30", "-3", "0" - the label says it is UTC.
        void appendZone(String& s, int16_t minutes)
        {
            if (minutes != 0) s += minutes < 0 ? '-' : '+';
            const uint16_t m = uint16_t(minutes < 0 ? -minutes : minutes);
            s += m / 60;
            if (m % 60 == 0) return;
            s += ':';
            s += m % 60;
        }

        // The build callbacks run inside the WebSocket receive callback, i.e. in
        // the SDK's sys context. A flash write, a WiFi mode change or a reset
        // from there is not safe on the ESP8266, so a button only records the
        // request and tick() carries it out from loop().
        enum class Pending : uint8_t
        {
            None,
            WifiReconnect,
            MqttReconnect,
            Restart,
            AskUpdate,
            AskErase,
            Erase
        };
        Pending g_pending = Pending::None;
        // Apart from g_pending, so a button pressed right after typing the
        // password does not take its place.
        bool g_passwordEdited = false;

        // Heap low-water mark, sampled every loop. On 80 KB the peak is what
        // decides whether the panel, MQTT and the strip fit together.
        uint32_t g_minFreeHeap = UINT32_MAX;

        uint32_t g_lastPushMs = 0;
        bool g_reloadPending = false;

        // The page itself only says that an upload failed, and starts itself anew
        // three seconds later: the reason waits until it listens again.
        constexpr uint32_t kRefusedMs = 30000;
        const __FlashStringHelper* g_refused = nullptr;
        uint32_t g_refusedMs = 0;

        // Claims the right to send one unsolicited WebSocket message now.
        bool pushSlot()
        {
            const uint32_t now = millis();
            if (now - g_lastPushMs < kPushGapMs) return false;
            g_lastPushMs = now;
            return true;
        }

        bool trimVal(size_t key)
        {
            return hal::database().GyverDB::update(key, hal::dbString(key));
        }

        // The panel's -255..255 joystick as the Param's -100..100.
        int8_t stickAxis(int16_t v) { return int8_t(constrain(int32_t(v) * 100 / 255, -100, 100)); }

        // One widget per Param::Kind; a change goes straight to the lamp. Runs
        // in the sys context: everything here is a store into RAM - a press is a
        // counter step, the text only raises a flag for tick().
        //
        // The scalar kinds bind to the parameter's database key, so a change
        // from MQTT reaches an open panel through Settings' own update channel.
        // The composite kinds cannot: the database holds the packed word, and
        // Settings would hand that to a colour picker or a handle as it is. They
        // get ids next to the key instead (key + 1, + 2: a collision with another
        // hash is a 1 in 2^32 chance) and their values by pointer, so the panel
        // shows them as of the last page build.
        void paramWidget(sets::Builder& b, size_t id, core::Param& p)
        {
            app::Lamp& lamp = app::lamp();
            const auto stored = [&] { return int16_t(hal::database().get(id).toInt()); };
            switch (p.kind())
            {
            case core::Param::Kind::Hue:
                {
                    // The slider is tinted with the current hue so the user sees
                    // what they are picking. Settings cannot recolour a widget
                    // live, so the tint follows only on the next panel build.
                    const CRGB c = CHSV(uint8_t(p.get()), 255, 255);
                    const uint32_t rgb = (uint32_t(c.r) << 16) | (uint32_t(c.g) << 8) | c.b;
                    if (b.Slider(id, fs(p.label()), 0, 255, 1, "", nullptr, rgb)) lamp.setParam(p, stored());
                    return;
                }
            // A Switch lands in the database as a bool; toInt() reads it as 0/1.
            case core::Param::Kind::Switch:
                if (b.Switch(id, fs(p.label()))) lamp.setParam(p, stored());
                return;
            case core::Param::Kind::Select:
                if (b.Select(id, fs(p.label()), fs(p.options()))) lamp.setParam(p, stored());
                return;
            case core::Param::Kind::Color:
                {
                    uint32_t rgb = core::fromRgb565(uint16_t(p.get()));
                    if (b.Color(id + 1, fs(p.label()), &rgb)) lamp.setParam(p, int16_t(core::toRgb565(rgb)));
                    return;
                }
            case core::Param::Kind::Range:
                {
                    // Each handle reports on its own id; the other keeps its value.
                    uint8_t lo = p.lo();
                    uint8_t hi = p.hi();
                    if (b.Slider2(id + 1, id + 2, fs(p.label()), p.min(), p.max(), 1, "", &lo, &hi))
                        lamp.setParam(p, core::packRange(lo, hi));
                    return;
                }
            case core::Param::Kind::Button:
                if (b.Button(id, fs(p.label()))) lamp.setParam(p, 1);
                return;
            case core::Param::Kind::Joystick:
                {
                    // Settings' joystick has no label and no id of its own (it
                    // takes the next automatic one, stable as long as the
                    // widgets before it are), and always draws centred: a held
                    // position is not shown after a reload.
                    b.Label(fs(p.label()));
                    sets::Pos pos{};
                    if (b.Joystick(pos, p.spring()))
                        lamp.setParam(p, core::packStick(stickAxis(pos.x), stickAxis(pos.y)));
                    return;
                }
            case core::Param::Kind::Text:
                // The lamp's one text slot, not a per-effect value: whichever
                // text effect is active edits the same string.
                if (b.Input(app::keys::kText, fs(p.label()))) lamp.textEdited();
                return;
            case core::Param::Kind::Slider: break;
            }
            if (b.Slider(id, fs(p.label()), p.min(), p.max(), 1)) lamp.setParam(p, stored());
        }

        // Categories that have effects; an empty one is never offered.
        template <typename F>
        void forEachCategory(F&& f)
        {
            uint8_t pos = 0;
            for (uint8_t i = 0; i < core::kCategoryCount; ++i)
            {
                const core::Category c = core::Category(i);
                if (core::Registry::count(c) != 0) f(c, pos++);
            }
        }

        // The page carries the names of one category only, so its size does
        // not grow with the catalogue. The option strings are built for a page
        // build and dropped with it; a "set" needs only the positions.
        void buildEffectSelects(sets::Builder& b)
        {
            app::Lamp& lamp = app::lamp();
            // The owner's choice, not what is on the matrix yet: a category
            // change followed by an effect pick within the 300 ms fade must
            // index into the new category.
            const core::EffectInfo* current = lamp.selectedEffect();
            if (current == nullptr) return;

            const core::Category category = current->category();
            const bool building = b.build.isBuild();

            String options;
            forEachCategory([&](core::Category c, uint8_t pos)
            {
                if (c == category) g_uiCategory = pos;
                if (!building) return;
                if (pos != 0) options += ';';
                options += fs(core::categoryName(c));
            });
            if (b.Select(kIdCategory, F("Категория"), options, &g_uiCategory))
            {
                forEachCategory([&](core::Category c, uint8_t pos)
                {
                    if (pos == g_uiCategory) lamp.selectCategory(c);
                });
            }

            options = String();
            if (building)
            {
                // The registry is sorted by category: one run from its first entry.
                const core::EffectInfo* first = core::Registry::first(category);
                size_t length = 0;
                for (const core::EffectInfo* e = first; e != nullptr && e->category() == category; e = e->next())
                    length += e->name().length() + 1;
                options.reserve(length); // one allocation, not one per name
                for (const core::EffectInfo* e = first; e != nullptr && e->category() == category; e = e->next())
                {
                    if (e != first) options += ';';
                    options += fs(e->name());
                }
            }
            g_uiEffect = uint8_t(core::Registry::indexInCategory(current));
            // No b.reload() here: the new effect is built only after the 300 ms
            // fade-out, and a rebuild now would still list the old parameters.
            // tick() reloads the panel once Lamp reports the activation.
            if (b.Select(kIdEffect, F("Эффект"), options, &g_uiEffect))
                lamp.selectEffect(core::Registry::at(category, g_uiEffect));
        }

        // A change here decides which of these widgets are shown, hence the
        // page rebuilds. Values go by pointer: nothing is in the database
        // until the owner touches it.
        void buildFavourites(sets::Builder& b)
        {
            app::Lamp& lamp = app::lamp();
            const core::EffectInfo* current = lamp.selectedEffect();
            if (current == nullptr) return;
            const core::Favourites marked = lamp.favourites();

            bool on = marked.has(current->id());
            if (!on && !marked.hasRoom())
                b.Label(F("В избранном уже 16 эффектов"));
            else if (b.Switch(kIdFavourite, F("В избранном"), &on) && lamp.setFavourite(on))
                g_reloadPending = true;

            uint8_t step = 0;
            while (core::Carousel::kSteps[step] != lamp.carousel()) ++step;
            if (b.Select(kIdCarousel, F("Менять эффекты"), F("Выкл;5 минут;15 минут;30 минут;60 минут"), &step) &&
                step < sizeof(core::Carousel::kSteps))
            {
                lamp.setCarousel(core::Carousel::kSteps[step]);
                g_reloadPending = true;
            }
            if (lamp.carousel() == 0) return;
            if (marked.present() < 2)
            {
                b.Label(F("Добавьте в избранное хотя бы два"));
                return;
            }
            bool shuffle = lamp.shuffle();
            if (b.Switch(kIdShuffle, F("Вперемешку"), &shuffle)) lamp.setShuffle(shuffle);
        }

        // Nothing for a lamp without a pair: it has nobody to greet.
        void buildBeacon(sets::Builder& b)
        {
            const bool called = app::lamp().beacon().calling();
            if (!called && pairAddress().isEmpty()) return;
            if (!called && !mqtt::connected())
                b.Label(F("Привет не послать: нет связи"));
            else if (b.Button(kIdBeacon, called ? F("Ответить на привет") : F("Послать привет")))
                app::lamp().pressBeacon();
        }

        void buildLampMenu(sets::Builder& b)
        {
            app::Lamp& lamp = app::lamp();
            GyverDBFile& db = hal::database();
            sets::Menu menu(b, F("Лампа"));

            if (b.Switch(app::keys::kPower, F("Питание")))
                lamp.setPower(db.get(app::keys::kPower).toBool());

            // At night the slider still moves and is saved; say why the light does not follow.
            if (b.Slider(app::keys::kBrightness, lamp.quiet() ? F("Яркость (сейчас тихие часы)") : F("Яркость"), 1, 100, 1, "%"))
                lamp.setBrightness(uint8_t(db.get(app::keys::kBrightness).toInt()));

            buildEffectSelects(b);
            buildFavourites(b);
            sleepSelect(b);
            buildBeacon(b);

            // Everything below comes from the effect's Param declarations. The keys
            // are the same ones Lamp reads the parameters back from at boot.
            if (lamp.hasParams())
            {
                sets::Group group(b, F("Параметры"));
                const uint32_t effect = lamp.effect()->id();
                lamp.forEachParam([&](core::Param& p) { paramWidget(b, hal::paramKey(effect, p.key()), p); });
                memlog::sampleStack();
            }
        }

#ifdef LAMP_MODULES
        // On the panel's first screen, not in a menu: the way to the store, what
        // room there is for it, and an effect that has been switched off.
        void buildStoreGroup(sets::Builder& b)
        {
            sets::Group group(b, F("Эффекты"));
            const bool building = b.build.isBuild();
            b.Link(F("Магазин эффектов"), F("/store"));

            String text;
            if (building)
            {
                const modules::Usage u = modules::usage();
                const auto part = [&text](const __FlashStringHelper* name, uint32_t bytes)
                {
                    text += name;
                    text += (bytes + 512) / 1024;
                    text += F(" КБ");
                };
                part(F("занято "), u.modules);
                part(F(" · свободно "), u.free);
            }
            b.Paragraph(kIdStoreMem, F("Место для эффектов"), text);

            // Crashed twice with nobody to blame: nothing to switch on again, the
            // next start loads the modules by itself.
            if (modules::skipped()) b.Paragraph(kIdStoreNote, F("Сбой"), building ? moduleNote() : String());

            // The note and the button are one widget, the page has little room.
            for (uint32_t m = modules::nextInstalled(0); m != 0; m = modules::nextInstalled(m))
            {
                const modules::Installed i = modules::describe(m);
                if (i.state != modules::State::Off) continue;
                text = String();
                if (building)
                {
                    text += F("Включить «");
                    text += fs(i.name);
                    text += F("» после сбоя");
                }
                if (b.Button(i.id, text)) modules::requestEnable(i.id); // ends in a restart
            }
        }
#endif

        void buildWifiMenu(sets::Builder& b)
        {
            sets::Menu menu(b, F("WiFi"));
            if (b.Input(kWifiSsid, F("Сеть (только 2,4 ГГц)"))) trimVal(kWifiSsid);
            if (b.Pass(kWifiPass, F("Пароль"))) trimVal(kWifiPass);
            // Paragraph, not Label: a Label is one line on the right and the
            // status with an address and a reason does not fit it.
            b.Paragraph(kIdWifiState, F("Состояние"), wifi::status());
            if (b.Button(kIdWifiReconnect, F("Подключить"))) g_pending = Pending::WifiReconnect;
        }

        void buildMqttMenu(sets::Builder& b)
        {
            sets::Menu menu(b, F("MQTT"));
            if (b.Input(kMqttHost, F("Сервер"))) trimVal(kMqttHost);
            if (b.Number(kMqttPort, F("Порт"), nullptr, 1, 65535)) mqtt::repairPort();
            if (b.Input(kMqttUser, F("Пользователь"))) trimVal(kMqttUser);
            if (b.Pass(kMqttPass, F("Пароль"))) trimVal(kMqttPass);
            b.Paragraph(kIdMqttState, F("Состояние"), mqtt::status());
            if (b.Button(kIdMqttReconnect, F("Подключить"))) g_pending = Pending::MqttReconnect;
        }

        String timeText()
        {
            const core::Clock& clock = core::env().clock;
            if (!clock.valid) return F("неизвестно");
            char hhmm[8];
            snprintf_P(hhmm, sizeof(hhmm), PSTR("%02u:%02u"), clock.hour, clock.minute);
            return hhmm;
        }

        // The "Состояние" line of the master's page, as of the page build: reopening
        // the menu refreshes it. Not pushed - riding on pushLog() would cost ~330 B
        // of the worst-case heap (tools/memory_budget.py) for a live number.
        String statusLine()
        {
            String info;
            info += F("IP ");
            info += WiFi.localIP().toString();
            info += F(" · RSSI ");
            info += WiFi.RSSI();
            info += F(" · ");
            info += app::lamp().fps();
            info += F(" к/с · время ");
            info += timeText();
            // What the effect's render() takes of the 16.7 ms frame, average
            // and worst of the last seconds (app::Lamp::RenderCost).
            const app::RenderCost cost = app::lamp().renderCost();
            if (cost.frames != 0)
            {
                info += F(" · кадр эффекта ");
                info += msText(cost.avgUs);
                info += F(" мс (макс ");
                info += msText(cost.maxUs);
                info += ')';
            }
            return info;
        }

        // Settings' file list opens and deletes the settings file at a touch: not
        // for the owner's eyes.
        void turnPage(sets::Builder& b)
        {
            settings.config.useFS = g_service;
            b.reload();
        }

        void buildSystemMenu(sets::Builder& b)
        {
            sets::Menu menu(b, F("Система"));
            if (b.Input(kLampName, F("Имя лампы"))) trimVal(kLampName);
            if (b.Input(kPairName, F("Парная лампа (по MQTT)"))) trimVal(kPairName);
            // Right under the two fields that count from the restart.
            if (b.Button(kIdRestart, F("Применить и перезагрузить"))) g_pending = Pending::Restart;
            if (b.Pass(kPanelPass, F("Пароль панели")))
            {
                trimVal(kPanelPass);
                g_passwordEdited = true;
            }

            b.Label(kIdInfo, F("Время"), timeText());

            // An offset from UTC and one daylight-saving rule (hal/Clock.h). The
            // Select holds a position in kZoneQuarters; an offset stored that
            // is not in the list shows as the first entry until changed.
            {
                const int16_t current = app::lamp().utcOffset();
                String zones;
                g_uiZone = 0;
                for (uint8_t i = 0; i < kZoneCount; ++i)
                {
                    if (zoneMinutes(i) == current) g_uiZone = i;
                    if (!b.build.isBuild()) continue;
                    if (i != 0) zones += ';';
                    appendZone(zones, zoneMinutes(i));
                }
                // Applied right here: storing an int and two words of the clock
                // is all it takes, nothing a sys-context callback must avoid.
                if (b.Select(kIdZone, F("Часовой пояс (Москва +3)"), zones, &g_uiZone) && g_uiZone < kZoneCount)
                    app::lamp().setUtcOffset(zoneMinutes(g_uiZone));
                if (b.Switch(app::keys::kSummerTime, F("Летнее время (Европа)")))
                    app::lamp().setSummerTime(app::lamp().summerTime());
            }

            // The questions come with the update that opens them, not in every page.
            bool sure = false;
#ifdef LAMP_MODULES
            b.Paragraph(kIdUpdateState, F("Прошивка"), update::status());
            if (!update::ownBuild()) b.Switch(kUpdateAuto, F("Обновляться самой, ночью"));
            if (b.Button(kIdUpdate, F("Обновить сейчас"))) g_pending = Pending::AskUpdate;
            if (b.Confirm(kIdUpdateSure, "", &sure) && sure) update::request();
#endif

            if (b.Button(kIdErase, F("Стереть всё и начать заново"), sets::Colors::Red)) g_pending = Pending::AskErase;
            if (b.Confirm(kIdEraseSure, "", &sure) && sure) g_pending = Pending::Erase;
            if (b.Switch(kIdService, F("Для мастера"), &g_service)) turnPage(b);
            memlog::sampleStack();
        }

        // What only the master's page has and a press or a change may name.
        void buildServiceControls(sets::Builder& b)
        {
            if (b.Button(kIdCheck, F("Проверить матрицу"))) app::lamp().checkMatrix();
#ifdef LAMP_MODULES
            bool developer = modules::developer();
            if (b.Switch(kIdDeveloper, F("Режим разработчика"), &developer)) modules::setDeveloper(developer);
            // Not in the label: a phone cuts a long one, and the switch with it.
            b.Label(F("Ставит и непроверенные эффекты"));
#endif
        }

        // Shown instead of the owner's page and not at the end of it: the
        // journal and everybody's settings together are the most heap a page can
        // ask for, and nobody needs both at once (docs/memory.md).
        void buildServicePage(sets::Builder& b)
        {
            sets::Group group(b, F("Для мастера"));
            if (b.Switch(kIdService, F("Для мастера"), &g_service)) turnPage(b);
            // For the cost of a frame in the status line, effect by effect.
            buildEffectSelects(b);

            b.Paragraph(kIdInfo, F("Состояние"), statusLine());
            String mem;
            mem += F("свободно ");
            mem += ESP.getFreeHeap();
            mem += F(" · минимум ");
            mem += g_minFreeHeap;
            mem += F(" · блок ");
#ifdef ESP8266
            mem += ESP.getMaxFreeBlockSize();
            mem += F(" · стек loop ");
            mem += ESP.getFreeContStack();
#else
            mem += ESP.getMaxAllocHeap();
#endif
            b.Paragraph(kIdMem, F("Память, байт"), mem);
            b.Paragraph(kIdWifiState, F("WiFi"), wifi::status());
            b.Paragraph(kIdMqttState, F("MQTT"), mqtt::status());
            buildServiceControls(b);
            // The one journal of the lamp: a Log widget is its buffer's size in
            // the page and in each pushLog() packet.
            b.Log(kIdLog, log());
            if (b.Button(kIdRestart, F("Применить и перезагрузить"))) g_pending = Pending::Restart;
            memlog::sampleStack();
        }

        void build(sets::Builder& b)
        {
            // Without this the page of somebody who has not logged in is one empty
            // menu, and Settings does not say where its password field is.
            if (!b.build.granted)
            {
                sets::GuestAccess guest(b);
                b.Paragraph(F("Нужен пароль панели"), F("Нажмите ☰ вверху, затем красный ключ."));
                return;
            }
            if (g_service && b.build.isBuild())
            {
                buildServicePage(b);
                return;
            }
            // A change is looked for among the widgets of both pages: a phone may
            // still have the other one open.
            if (!b.build.isBuild()) buildServiceControls(b);
            buildLampMenu(b);
            routineMenu(b);
#ifdef LAMP_MODULES
            buildStoreGroup(b);
#endif
            buildWifiMenu(b);
            buildSystemMenu(b);
            buildMqttMenu(b);
        }

        // At once, not at the next restart: whoever has changed the password
        // believes the old one is dead. From loop(): the change goes to flash
        // first, a lamp unplugged now must not come back with the old one.
        void changePassword()
        {
            hal::storage().flush();
            applyPassword();
            logInfo(F("Панель: пароль изменён"));
            if (hal::database().get(kPanelPass).length() == 0) return; // any signature will do
            // Every open page still signs with the old one. Settings would
            // just show it empty after the reload, so say what to do.
            settings.updater().notice(F("Пароль изменён. Обновите страницу и войдите с новым"));
            settings.reload();
        }
    }

    void applyPassword()
    {
        // An empty one hashes to 0, which is Settings' "no password".
        settings.setPass(hal::dbString(kPanelPass));
    }

    void begin()
    {
        // init() writes only into a fresh database; afterwards the panel's own field wins.
        GyverDBFile& db = hal::database();
        db.init(kPanelPass, LAMP_PANEL_PASS);
        applyPassword();

        settings.setProjectInfo("SmartLamp", "https://github.com/RuVl/SmartLamp");
        settings.config.sliderTout = kSliderThrottleMs;
        settings.config.useFS = g_service;
        settings.onBuild(build);
        // Every page load brings the browser's time. With no server in reach -
        // no internet at home, or the lamp still on its own access point - it
        // is the only one the clock and the sunrise can have.
        settings.rtc.onSync([](uint32_t unixSeconds) { hal::wallClock().suggest(unixSeconds); });
        settings.begin();
        settings.http().addHandler(new SetupPortal());
#ifdef LAMP_MODULES
        addModuleRoutes(settings);
        addStorePage(settings);
#endif
    }

    void tick()
    {
        const uint32_t freeHeap = ESP.getFreeHeap();
        if (freeHeap < g_minFreeHeap) g_minFreeHeap = freeHeap;

        settings.tick();

        if (app::lamp().consumeActivated()) g_reloadPending = true;
        if (g_reloadPending && pushSlot())
        {
            g_reloadPending = false;
            settings.reload(); // sends only to a focused panel, else defers to its next request
        }

        if (g_passwordEdited)
        {
            g_passwordEdited = false;
            changePassword();
        }

        if (const __FlashStringHelper* why = settings.takeRefused())
        {
            logError(String(F("Прошивка не поставлена: ")) + why);
            g_refused = why;
            g_refusedMs = millis();
        }
        if (g_refused != nullptr)
        {
            if (millis() - g_refusedMs > kRefusedMs) g_refused = nullptr;
            else if (settings.listening() && pushSlot())
            {
                settings.updater().alert(g_refused);
                g_refused = nullptr;
            }
        }

        const Pending pending = g_pending;
        g_pending = Pending::None;
        if (pending == Pending::None) return;
        if (pending == Pending::AskUpdate)
        {
            settings.updater().update(kIdUpdateSure,
                F("Поставить новую версию, если она есть? Панель закроется на пару минут, потом картинка "
                  "замрёт секунд на десять. Не выключайте лампу из розетки."));
            return;
        }
        if (pending == Pending::AskErase)
        {
            settings.updater().update(kIdEraseSure,
                F("Лампа забудет WiFi, пароли и настройки и покажет новый пароль, как из коробки. "
                  "Установленные эффекты останутся. Свет погаснет, это займёт до минуты."));
            return;
        }
        if (pending == Pending::Erase)
        {
            if (hal::requestWipe()) // the next start erases
            {
                rollback::beforeRestart();
                ESP.restart();
            }
            logError(F("Стереть настройки не удалось: ошибка флеша"));
            return;
        }

        hal::storage().flush(); // the panel edited the database; keep the change
        switch (pending)
        {
            case Pending::WifiReconnect: wifi::reconnect(); break;
            case Pending::MqttReconnect: mqtt::reconnect(); break;
            case Pending::Restart:
                rollback::beforeRestart();
                ESP.restart();
                break;
            default: break;
        }
    }

    bool pushLog()
    {
        static uint32_t last = 0;
        const uint32_t now = millis();
        if (now - last < kLogPushMs || !pushSlot()) return false;
        last = now;
        // The Logger overload streams the journal straight into the packet: no
        // 768 B String copy on the heap for every push.
        auto packet = settings.updater(); // sent when it goes out of scope
        packet.update(kIdWifiState, wifi::status())
            .update(kIdMqttState, mqtt::status());
        if (g_service) packet.update(kIdLog, log());
        return true;
    }

    bool focused() { return settings.focused(); }

    uint32_t usedMs() { return settings.usedMs(); }

    void refresh() { g_reloadPending = true; }

    void suspend() { settings.suspend(); }
    void resume() { settings.http().begin(); }
}
