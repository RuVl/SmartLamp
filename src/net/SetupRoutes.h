#pragma once
// The first-start page (Setup.h) and what makes a phone open it by itself.
//
//     GET  /setup            the page
//     GET  /setup/state      what it shows: networks around, how joining goes
//     POST /setup/join       ssid=, pass=
//     POST /setup/ask        what=scan | skip | panel
//
// A phone that joins a WiFi asks a known address whether there is internet
// behind it. The panel's DNS answers every name with the lamp, so the question
// arrives here, and anything but the expected answer makes Android and iOS
// open what they got: a redirect to the page.
//
// No password is asked: all this is served only to a phone on the lamp's own
// network, which has typed it. Header-only and included by WebUi.cpp alone,
// like SettingsWs.h.

#include "Setup.h"
#include "SetupPageData.h"
#include "Wifi.h"

namespace net::web
{
    // One handler for everything: each costs heap for good. Added after the
    // panel's own, so it catches what they did not take, before the panel's
    // catch-all does.
    class SetupPortal final : public AsyncWebHandler
    {
    public:
        bool canHandle(AsyncWebServerRequest* r) const override
        {
            if (!setup::pageOpen() || !onAccessPoint(r)) return false;
            if (r->host() != WiFi.softAPIP().toString()) return r->method() == HTTP_GET; // the phone's question
            const String& url = r->url();
            if (url.equals(F("/setup")) || url.startsWith(F("/setup/"))) return true;
            return url.equals(F("/")) && r->method() == HTTP_GET && setup::pageFirst() && !r->hasParam(F("panel"));
        }

        // Or the server would not parse the POST body.
        bool isRequestHandlerTrivial() const override { return false; }

        // Sys context: answers from memory and leaves notes for setup::tick().
        void handleRequest(AsyncWebServerRequest* r) override
        {
            const String& url = r->url();
            const bool own = r->host() == WiFi.softAPIP().toString() && url.startsWith(F("/setup"));
            if (!own)
            {
                AsyncWebServerResponse* res = r->beginResponse(302);
                res->addHeader(F("Location"), String(F("http://")) + WiFi.softAPIP().toString() + F("/setup"));
                send(r, res);
            }
            else if (r->method() == HTTP_POST)
            {
                r->send(url.equals(F("/setup/join")) ? join(r) : url.equals(F("/setup/ask")) ? ask(r) : 404);
            }
            else if (url.equals(F("/setup/state")))
            {
                send(r, r->beginResponse(200, F("application/json"), setup::stateJson()));
            }
            else
            {
                AsyncWebServerResponse* res = r->beginResponse(200, F("text/html"), kSetupPage, sizeof(kSetupPage));
                res->addHeader(F("Content-Encoding"), F("gzip"));
                send(r, res);
            }
        }

    private:
        // The lamp's address on its own network, reached from a phone on it. A
        // computer at home could route a packet to that address too, but its
        // own one gives it away.
        static bool onAccessPoint(AsyncWebServerRequest* r)
        {
            if (!wifi::accessPointUp()) return false;
            const IPAddress own = WiFi.softAPIP();
            const IPAddress peer = r->client()->remoteIP();
            return r->client()->localIP() == own && peer[0] == own[0] && peer[1] == own[1] && peer[2] == own[2];
        }

        static void send(AsyncWebServerRequest* r, AsyncWebServerResponse* res)
        {
            res->addHeader(F("Cache-Control"), F("no-store"));
            r->send(res);
        }

        static String field(AsyncWebServerRequest* r, const __FlashStringHelper* name)
        {
            const AsyncWebParameter* p = r->getParam(String(name), true);
            return p != nullptr ? p->value() : String();
        }

        static int join(AsyncWebServerRequest* r)
        {
            return setup::askJoin(field(r, F("ssid")), field(r, F("pass"))) ? 202 : 400;
        }

        static int ask(AsyncWebServerRequest* r)
        {
            const String what = field(r, F("what"));
            if (what.equals(F("scan"))) setup::ask(setup::Ask::Scan);
            else if (what.equals(F("skip"))) setup::ask(setup::Ask::Skip);
            else if (what.equals(F("panel"))) setup::ask(setup::Ask::PanelPassword);
            else return 400;
            return 202;
        }
    };
}
