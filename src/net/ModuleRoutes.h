#pragma once
// HTTP access to the module store (src/modules), beside the panel and behind
// its password:
//
//     GET  /module                  what is installed, the flash usage, the progress
//     POST /module?at=N[&more=1]    one piece of a module file, as the raw body
//     POST /module/remove?id=N[&more=1]
//     POST /module/enable?id=N      a module the crash guard switched off
//     POST /module/restart          ends a batch made with more=1
//     POST /module/dev?on=0|1       developer mode
//
// A POST only leaves the work for loop(): 202 taken, 409 the lamp is busy. A
// piece is in flash once GET reports the next offset; a failure is in its
// `error`. tools/module.py is the client. Header-only and included by
// WebUi.cpp alone, like SettingsWs.h.

#include "Config.h"
#include "Log.h"
#include "SettingsWs.h"
#include "core/Registry.h"
#include "modules/Store.h"

namespace net::web
{
    // For the owner, in the panel: what the crash guard did. Empty if nothing.
    inline String moduleNote()
    {
        if (modules::skipped())
            return F("Лампа дважды перезапустилась из-за сбоя. До следующего запуска она светит белым, "
                     "без будильника, смены эффектов и эффектов из магазина. Ваши настройки сохранены.");
        String s;
        for (uint32_t m = modules::nextInstalled(0); m != 0; m = modules::nextInstalled(m))
        {
            const modules::Installed i = modules::describe(m);
            if (i.state != modules::State::Off) continue;
            s += s.isEmpty() ? F("Отключены, потому что лампа с ними перезапускалась: «") : F(", «");
            s += net::fs(i.name);
            s += F("»");
        }
        return s;
    }

    // The answer to GET /module, made as it is sent. In one String it would be
    // 2 KB with twenty modules, twice over while the server copies it, and a
    // client polls it during an install.
    class ModuleState
    {
    public:
        // Fills the server's buffer; 0 ends the answer.
        size_t fill(uint8_t* out, size_t max)
        {
            size_t n = 0;
            while (n < max)
            {
                if (sent_ == piece_.length())
                {
                    piece_ = String();
                    sent_ = 0;
                    if (!next()) break;
                }
                const size_t part = std::min(max - n, size_t(piece_.length() - sent_));
                memcpy(out + n, piece_.c_str() + sent_, part);
                sent_ += part;
                n += part;
            }
            return n;
        }

    private:
        enum class Part : uint8_t { Head, BuiltIn, Installed, End } part_ = Part::Head;
        uint16_t effect_ = 0;
        uint32_t module_ = 0;
        bool first_ = true;
        String piece_;
        size_t sent_ = 0;

        void number(const __FlashStringHelper* key, uint32_t value)
        {
            piece_ += key;
            piece_ += value;
        }

        void text(const __FlashStringHelper* key, const String& value)
        {
            piece_ += key;
            piece_ += '"';
            for (const char c : value)
            {
                if (c == '"' || c == '\\') piece_ += '\\';
                if (uint8_t(c) >= ' ') piece_ += c;
            }
            piece_ += '"';
        }

        void comma()
        {
            if (!first_) piece_ += ',';
            first_ = false;
        }

        static const __FlashStringHelper* stateName(modules::State s)
        {
            switch (s)
            {
            case modules::State::Ok: return F("ok");
            case modules::State::Off: return F("off");
            case modules::State::Abi: return F("abi");
            case modules::State::Broken: return F("broken");
            case modules::State::Builtin: return F("builtin");
            }
            return F("broken");
        }

        void head()
        {
            const modules::Usage u = modules::usage();
            piece_.reserve(400);
            number(F("{\"target\":"), modules::kTargetEsp8266);
            number(F(",\"format\":"), modules::kFormat);
            number(F(",\"abi\":"), modules::kAbi);
            number(F(",\"exports\":"), modules::exportCount());
            number(F(",\"arena\":"), EFFECT_ARENA_SIZE);
            number(F(",\"matrix\":["), MATRIX_WIDTH);
            number(F(","), MATRIX_HEIGHT);
            number(F(","), MATRIX_WRAP_X);
            piece_ += F("],\"fw\":\"" LAMP_VERSION "\",\"dev\":");
            piece_ += modules::developer() ? F("true") : F("false");
            number(F(",\"firmware\":"), u.firmware);
            number(F(",\"modules\":"), u.modules);
            number(F(",\"free\":"), u.free);
            number(F(",\"next\":"), modules::nextOffset());
            piece_ += F(",\"done\":");
            piece_ += modules::done() ? F("true") : F("false");
            piece_ += F(",\"pending\":");
            piece_ += modules::pending() ? F("true") : F("false");
            const char* error = modules::error();
            text(F(",\"error\":"), error != nullptr ? String(reinterpret_cast<const __FlashStringHelper*>(error)) : String());
            text(F(",\"note\":"), moduleNote());
            piece_ += F(",\"builtin\":[");
        }

        // The next piece of the answer; false after the last.
        bool next()
        {
            switch (part_)
            {
            case Part::Head:
                head();
                part_ = Part::BuiltIn;
                return true;
            case Part::BuiltIn:
                while (const core::EffectInfo* e = core::Registry::at(effect_))
                {
                    ++effect_;
                    if (!modules::builtIn(*e)) continue;
                    comma();
                    piece_ += e->id();
                    return true;
                }
                piece_ += F("],\"list\":[");
                first_ = true;
                part_ = Part::Installed;
                return true;
            case Part::Installed:
                // By address: a module installed or removed between two parts
                // of the answer does not upset the walk.
                module_ = modules::nextInstalled(module_);
                if (module_ != 0)
                {
                    const modules::Installed i = modules::describe(module_);
                    comma();
                    number(F("{\"id\":"), i.id);
                    number(F(",\"size\":"), i.fileSize);
                    number(F(",\"flash\":"), i.flash);
                    number(F(",\"version\":"), i.version);
                    text(F(",\"name\":"), String(net::fs(i.name)));
                    piece_ += F(",\"state\":\"");
                    piece_ += stateName(i.state);
                    piece_ += F("\"}");
                    return true;
                }
                piece_ += F("]}");
                part_ = Part::End;
                return true;
            case Part::End: break;
            }
            return false;
        }
    };

    inline void addModuleRoutes(SettingsWs& panel)
    {
        const auto number = [](AsyncWebServerRequest* r, const __FlashStringHelper* key)
        {
            return r->hasParam(key) ? uint32_t(strtoul(r->getParam(key)->value().c_str(), nullptr, 10)) : 0;
        };
        const auto path = [](AsyncWebServerRequest* r, const __FlashStringHelper* p) { return r->url() == p; };

        // Two handlers for the lot, told apart by the path: "/module" also
        // matches what is below it, and every handler costs ~100 B of heap for good.
        panel.http().on(String(F("/module")).c_str(), HTTP_GET, [&panel](AsyncWebServerRequest* r)
        {
            if (!panel.allowed(r)) return r->send(401);
            r->sendChunked(F("application/json"), [state = ModuleState()](uint8_t* out, size_t max, size_t) mutable
            {
                return state.fill(out, max);
            });
        });
        panel.http().on(
            String(F("/module")).c_str(), HTTP_POST,
            [&panel, number, path](AsyncWebServerRequest* r)
            {
                if (!panel.allowed(r)) return r->send(401);
                bool taken = false;
                // The body has been through the callback below by now; it left
                // a mark if the store took all of it.
                if (path(r, F("/module"))) taken = r->_tempObject != nullptr;
                else if (path(r, F("/module/remove")))
                    taken = modules::requestRemove(number(r, F("id")), number(r, F("more")) != 0);
                else if (path(r, F("/module/enable"))) taken = modules::requestEnable(number(r, F("id")));
                else if (path(r, F("/module/restart"))) taken = modules::requestRestart();
                else if (path(r, F("/module/dev")))
                {
                    modules::setDeveloper(number(r, F("on")) != 0);
                    taken = true;
                }
                else return r->send(404);
                r->send(taken ? 202 : 409);
            },
            nullptr,
            [&panel, number, path](AsyncWebServerRequest* r, uint8_t* data, size_t len, size_t index, size_t total)
            {
                if (!panel.allowed(r) || !path(r, F("/module"))) return;
                const bool taken = modules::feed(number(r, F("at")), number(r, F("more")) != 0, data, len, index, total);
                // The server free()s it with the request.
                if (taken && index + len == total) r->_tempObject = malloc(1);
            });
    }
}
