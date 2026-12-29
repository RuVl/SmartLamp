#pragma once
// GET /store: the lamp's own store page. It frames the storefront from the
// internet and does with the lamp what the person confirms (StorePage.html).
// The page is the same for everyone and holds no secrets, so it needs no
// password; what it asks of /module does.
//
// Sent straight from flash in pieces of two TCP segments: serving it takes ~2 KB
// of heap, whatever its size. Header-only and included by WebUi.cpp alone, like
// SettingsWs.h.

#include "SettingsWs.h"
#include "StorePageData.h"

namespace net::web
{
    inline void addStorePage(SettingsWs& panel)
    {
        panel.http().on(String(F("/store")).c_str(), HTTP_GET, [](AsyncWebServerRequest* r)
        {
            AsyncWebServerResponse* page =
                r->beginResponse_P(200, F("text/html; charset=utf-8"), kStorePage, sizeof(kStorePage));
            if (page == nullptr) return r->send(503);
            page->addHeader(F("Content-Encoding"), F("gzip"));
            page->addHeader(F("Cache-Control"), F("no-cache")); // a new firmware may bring another page
            r->send(page);
        });
    }
}
