#pragma once
// The panel's WebSocket transport: Settings' own SettingsAsyncWS, except that a
// message the TCP stack delivered in pieces is put back together before
// Settings reads it.
//
// AsyncWebSocket hands a frame over in as many pieces as it arrived in, with
// AwsFrameInfo saying where each piece belongs. SettingsAsyncWS ignores that
// and parses every piece as a whole message, so a split "set" is misread and
// the change is lost. Splits are what a fast panel produces: while the lamp is
// busy its TCP window fills, and the browser cuts its stream wherever the
// window ends. (A split inside the frame header used to be worse - the esphome
// fork of the server read the header past the segment and corrupted the heap;
// platformio.ini pins the fork that parses it byte by byte.)
//
// It also takes the firmware upload over from Settings (see addOta()) and turns
// away requests other sites make through the owner's browser (see Gate).
//
// Header-only and included by WebUi.cpp alone: Settings' headers carry the
// page itself as arrays, and a second translation unit would link them twice.

// Settings answers with "Access-Control-Allow-Origin: *" otherwise: any site
// open in the owner's browser could read the panel page, the WiFi password in it.
#define SETS_NO_CORS

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <SettingsAsync.h>
#pragma GCC diagnostic pop

#include <eboot_command.h>
#include <memory>
#include <new>
#include <vector>

#include "Setup.h"
#include "UpdateGuard.h"
#include "WebGuard.h"

namespace net
{
    class SettingsWs final : public SettingsAsync
    {
    public:
        using SettingsAsync::SettingsAsync;
        using SettingsAsync::updater;

        void begin()
        {
            setWSPort(80);
            // The lamp's pages must not be shown inside another site, where a
            // click meant for that site would land on them.
            DefaultHeaders::Instance().addHeader(F("X-Frame-Options"), F("DENY"));
            server.addHandler(new Gate(*this)); // sees every request first
            addOta(); // before Settings' own /ota: the first handler wins
            SettingsAsync::begin();
            ws_.onEvent([this](AsyncWebSocket*, AsyncWebSocketClient* client, AwsEventType type, void* arg,
                               uint8_t* data, size_t len)
            {
                if (type == WS_EVT_DATA) onData(client->id(), *static_cast<const AwsFrameInfo*>(arg), data, len);
                else if (type == WS_EVT_DISCONNECT && client->id() == partialClient_) dropPartial();
            });
            server.addHandler(&ws_);
        }

        // For routes of our own beside the panel's (ModuleRoutes.h).
        AsyncWebServer& http() { return server; }

        // The panel's own check: ?auth= with the hash of its password.
        bool allowed(AsyncWebServerRequest* request)
        {
            const AsyncWebParameter* p = request->getParam(F("auth"));
            return authenticate(p != nullptr ? strtoul(p->value().c_str(), nullptr, 16) : 0);
        }

        void tick()
        {
            SettingsAsync::tick();
            ws_.cleanupClients();
        }

        // When somebody with the password last sent something, 0 if never. An
        // open panel does so every few seconds.
        [[nodiscard]] uint32_t usedMs() const { return usedMs_; }

        void suspend()
        {
            ws_.closeAll();
            server.end();
        }

        // Why the last uploaded firmware was not taken, once.
        const __FlashStringHelper* takeRefused()
        {
            const __FlashStringHelper* why = refused_;
            refused_ = nullptr;
            return why;
        }

        // Is a page there to hear what is sent to it?
        bool listening() { return focused() && ws_.count() != 0; }

    private:
        // Takes the requests that are not to be answered, before any other
        // handler, the WebSocket's included: whoever is refused here gets
        // neither a reply worth reading nor a side effect.
        class Gate final : public AsyncWebHandler
        {
        public:
            explicit Gate(SettingsWs& panel) : panel_(panel) {}

            bool canHandle(AsyncWebServerRequest* r) const override { return !panel_.admitted(r); }

            void handleRequest(AsyncWebServerRequest* r) override
            {
                if (guest(r))
                {
                    AsyncWebServerResponse* res = r->beginResponse(302);
                    res->addHeader(F("Location"), String(F("http://")) + WiFi.softAPIP().toString() +
                                                      (setup::pageOpen() ? F("/setup") : F("/")));
                    res->addHeader(F("Cache-Control"), F("no-store"));
                    r->send(res);
                    return;
                }
                r->send(403, F("text/plain; charset=utf-8"),
                        F("Запрос пришёл не со страницы лампы. Откройте панель по IP-адресу лампы."));
            }

        private:
            // A phone on the lamp's own access point, where every name leads to
            // the lamp, asking whether there is internet. It is sent to the
            // lamp's address, which is how the page pops up there. That is all
            // a foreign name gets, on this side too.
            static bool guest(AsyncWebServerRequest* r)
            {
                return r->method() == HTTP_GET && r->client()->localIP() == WiFi.softAPIP() &&
                       !guard::homeHost(r->host().c_str());
            }

            SettingsWs& panel_;
        };

        bool admitted(AsyncWebServerRequest* r)
        {
            const AsyncWebHeader* host = r->getHeader("Host");
            const char* self = host != nullptr ? host->value().c_str() : "";
            if (host != nullptr && !guard::homeHost(self)) return false;
            if (const AsyncWebHeader* origin = r->getHeader("Origin"))
                if (!guard::sameSite(origin->value().c_str(), self)) return false;
            // Its route takes whatever follows the name, too.
            return !r->url().startsWith(F("/settings")) || harmless(r, self);
        }

        // Settings' HTTP twin of the WebSocket, which the panel uses until the
        // socket is up. A change needs proof that our page asked for it - a GET
        // from another site carries no Origin, but no Referer of ours either.
        bool harmless(AsyncWebServerRequest* r, const char* self)
        {
            const AsyncWebParameter* p = r->getParam(F("action"));
            const size_t action = p != nullptr ? su::hash(p->value().c_str()) : 0;
            if (!allowed(r) && !forStrangers(action)) return false;
            switch (action)
            {
            case su::SH("set"):
            case su::SH("click"):
            case su::SH("remove"):
            case su::SH("create"): break;
            default: return true;
            }
            const AsyncWebHeader* from = r->getHeader("Referer");
            return from != nullptr && guard::sameSite(from->value().c_str(), self);
        }

        // What Settings may be asked without the password: the login page is a
        // "load", "fs" answers that access is denied. The rest it does not check
        // well: a "set" is stored before it looks at the password - any key, the
        // password's own included - and an "update" tells the latest changes.
        static bool forStrangers(size_t action)
        {
            return action == su::SH("load") || action == su::SH("discover") || action == su::SH("ping") ||
                   action == su::SH("fs");
        }

        // No image is larger than the megabyte it runs from; the form around it
        // adds a few hundred bytes to the request.
        static constexpr size_t kMaxUpload = 0x100000;

        const AsyncWebServerRequest* ota_ = nullptr; // the upload that owns Update
        bool otaDone_ = false;
        bool otaAccepted_ = false; // the answer is out and the restart is due
        const __FlashStringHelper* refused_ = nullptr;

        // Settings' own handler has two faults:
        //  - it asks Update for all the free flash instead of the image's size,
        //    so the image is staged right behind the running firmware, over the
        //    effect modules (src/modules). Asked for the real size, Update
        //    stages it in the second and third megabytes;
        //  - it leaves an interrupted upload open, and the next one is appended
        //    to it: the lamp would boot the mixture and never come up.
        // Runs in the sys context, as Settings' did: the flash writes happen here
        // because the upload cannot wait in RAM.
        void addOta()
        {
            server.on(
                "/ota", HTTP_POST,
                [this](AsyncWebServerRequest* r)
                {
                    if (!allowed(r)) return r->send(401);
                    if (ota_ == r && otaDone_)
                    {
                        r->send(200);
                        otaAccepted_ = true;
                        restart();
                        return;
                    }
                    const __FlashStringHelper* why = ota_ == r ? update_guard::refused() : nullptr;
                    if (why == nullptr) return r->send(500);
                    refused_ = why;
                    r->send(400, F("text/plain; charset=utf-8"), why);
                },
                [this](AsyncWebServerRequest* r, const String&, size_t index, uint8_t* data, size_t len, bool final)
                {
                    if (!allowed(r)) return;
                    if (index == 0 && ota_ == nullptr && !Update.isRunning() && r->contentLength() <= kMaxUpload)
                    {
                        ota_ = r;
                        otaDone_ = otaAccepted_ = false;
                        r->onDisconnect([this, r]
                        {
                            if (ota_ != r) return;
                            if (Update.isRunning()) Update.end(); // unfinished: drops it
                            // Cut between the last byte of the image and the end of the
                            // request: nobody was told it worked, and no later restart
                            // may take it up (LampBoard::arm in SelfUpdate.cpp).
                            if (!otaAccepted_) eboot_command_clear();
                            ota_ = nullptr;
                        });
                        eboot_command_clear(); // it would point at what is overwritten now
                        Update.runAsync(true);
                        Update.begin(r->contentLength(), U_FLASH);
                    }
                    if (ota_ != r || !Update.isRunning()) return;
                    if (len != 0 && Update.write(data, len) != len) return;
                    if (final) otaDone_ = Update.end(true);
                });
        }

        // The largest message the panel sends is a "set" of a password or a
        // name: a 14-byte header and the text. Anything longer is not ours.
        static constexpr size_t kMaxMessage = 256;

        AsyncWebSocket ws_{"/"};
        uint32_t replyTo_ = 0;
        volatile uint32_t usedMs_ = 0;

        // One message in assembly, on the heap only while it is split. A
        // second client starting a split message of its own takes the slot;
        // both panels being dragged at once is not worth a buffer each.
        uint8_t* partial_ = nullptr;
        size_t partialLen_ = 0;
        uint32_t partialClient_ = 0;

        void onData(uint32_t client, const AwsFrameInfo& info, uint8_t* data, size_t len)
        {
            // A message in several WebSocket frames: browsers do not send
            // those for a few hundred bytes, and Settings never expects one.
            if (!info.final || info.num != 0) return;

            if (info.index == 0 && len == info.len)
            {
                deliver(client, data, len); // the usual case: whole in one piece
                return;
            }

            if (info.index == 0)
            {
                dropPartial();
                if (info.len > kMaxMessage) return;
                partial_ = new (std::nothrow) uint8_t[size_t(info.len)];
                if (partial_ == nullptr) return;
                partialClient_ = client;
            }
            // A piece of a message whose start was dropped, or not the next one.
            if (partial_ == nullptr || client != partialClient_ || info.index != partialLen_) return;

            memcpy(partial_ + partialLen_, data, len);
            partialLen_ += len;
            if (partialLen_ < info.len) return;
            deliver(client, partial_, partialLen_);
            dropPartial();
        }

        void deliver(uint32_t client, uint8_t* data, size_t len)
        {
            WSHeader header;
            if (len < sizeof(header)) return;
            memcpy(&header, data, sizeof(header));
            const bool known = authenticate(header.auth);
            if (AsyncWebSocketClient* c = ws_.client(client)) c->_tempObject = known ? this : nullptr;
            if (!known && !forStrangers(header.action)) return;
            replyTo_ = client;
            parseWS(data, len);
            WSHeader from;
            if (len < sizeof(from)) return;
            memcpy(&from, data, sizeof(from));
            if (authenticate(from.auth)) usedMs_ = millis() | 1;
        }

        void dropPartial()
        {
            delete[] partial_;
            partial_ = nullptr;
            partialLen_ = 0;
            partialClient_ = 0;
        }

        void sendWS(uint8_t* data, size_t len, bool broadcast) override
        {
            if (!broadcast) ws_.binary(replyTo_, data, len);
            else if (authenticate(0)) ws_.binaryAll(data, len); // no password: everyone, silent or not
            else
            {
                // Settings means every open socket, but what it sends are new
                // values, a WiFi password as it is typed among them: only for
                // those whose last message had the password (deliver()).
                const auto shared = std::make_shared<std::vector<uint8_t>>(data, data + len);
                for (AsyncWebSocketClient& c : ws_.getClients())
                    if (c._tempObject != nullptr && c.status() == WS_CONNECTED) c.binary(shared);
            }
        }
    };
}
