#pragma once
// HTTP access to the module store (src/modules), beside the panel and behind
// its password:
//
//     GET  /module            what is installed, the flash usage, the progress
//     POST /module?at=N       one chunk of a module file, as the raw body
//     POST /module/remove?id= the effect's id, in decimal
//
// A POST only hands the chunk over; it is in flash once GET reports the next
// offset. tools/module.py is the client. Header-only and included by WebUi.cpp
// alone, like SettingsWs.h.

#include "Config.h"
#include "Log.h"
#include "SettingsWs.h"
#include "core/Registry.h"
#include "modules/Store.h"

namespace net::web
{
    inline String moduleState()
    {
        const modules::Usage u = modules::usage();
        String s;
        s.reserve(256);
        s += F("{\"firmware\":");
        s += u.firmware;
        s += F(",\"modules\":");
        s += u.modules;
        s += F(",\"free\":");
        s += u.free;
        s += F(",\"next\":");
        s += modules::nextOffset();
        s += F(",\"done\":");
        s += modules::done() ? F("true") : F("false");
        s += F(",\"error\":\"");
        if (const char* e = modules::error()) s += reinterpret_cast<const __FlashStringHelper*>(e);
        s += F("\",\"list\":[");
        bool first = true;
        for (uint32_t m = modules::nextInstalled(0); m != 0; m = modules::nextInstalled(m))
        {
            const auto* h = reinterpret_cast<const modules::Header*>(m); // whole words: readable in flash
            const core::EffectInfo* e = core::Registry::byId(core::flashRead(h->id));
            if (!first) s += ',';
            first = false;
            s += F("{\"id\":");
            s += core::flashRead(h->id);
            s += F(",\"size\":");
            s += core::flashRead(h->size);
            s += F(",\"version\":");
            s += core::flashRead(h->version);
            s += F(",\"name\":\"");
            // Not in the catalogue: made for another firmware, or skipped.
            if (e != nullptr) s += net::fs(e->name());
            else s += '?';
            s += F("\"}");
        }
        s += F("]}");
        return s;
    }

    inline void addModuleRoutes(SettingsWs& panel)
    {
        const auto number = [](AsyncWebServerRequest* r, const __FlashStringHelper* key)
        {
            return r->hasParam(key) ? uint32_t(strtoul(r->getParam(key)->value().c_str(), nullptr, 10)) : 0;
        };

        // Before /module, whose handler also takes every path below it.
        panel.http().on("/module/remove", HTTP_POST, [&panel, number](AsyncWebServerRequest* r)
        {
            if (!panel.allowed(r)) return r->send(401);
            modules::requestRemove(number(r, F("id")));
            r->send(202);
        });
        panel.http().on("/module", HTTP_GET, [&panel](AsyncWebServerRequest* r)
        {
            if (!panel.allowed(r)) return r->send(401);
            r->send(200, F("application/json"), moduleState());
        });
        panel.http().on(
            "/module", HTTP_POST,
            [&panel](AsyncWebServerRequest* r)
            {
                // The body has been through the callback below by now; it left
                // a mark if the store took all of it.
                if (!panel.allowed(r)) return r->send(401);
                r->send(r->_tempObject != nullptr ? 202 : 409);
            },
            nullptr,
            [&panel, number](AsyncWebServerRequest* r, uint8_t* data, size_t len, size_t index, size_t total)
            {
                if (!panel.allowed(r)) return;
                const bool taken = modules::feed(number(r, F("at")), data, len, index, total);
                // The server free()s it with the request.
                if (taken && index + len == total) r->_tempObject = malloc(1);
            });
    }
}
