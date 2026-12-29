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
// It also takes the panel's page (see panelPage(), addPanel()) and the firmware upload (see
// addOta()) over from Settings, turns away requests other sites make through
// the owner's browser (see Gate) and lets in as many visitors as there is
// memory for (see Door.h).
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
#include <osapi.h>
#include <atomic>
#include <memory>
#include <new>
#include <vector>

#include "Door.h"
#include "PanelPageData.h"
#include "PanelReply.h"
#include "Setup.h"
#include "UpdateGuard.h"
#include "WebGuard.h"

#include "app/Lamp.h"
#include "rollback/Rollback.h"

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
            addPanel(); // before Settings' own routes: the first handler wins
            addOta();
            SettingsAsync::begin();
            server.onNotFound([](AsyncWebServerRequest* r) { panelPage(r); }); // in place of Settings' own
            ws_.onEvent([this](AsyncWebSocket*, AsyncWebSocketClient* client, AwsEventType type, void* arg,
                               uint8_t* data, size_t len)
            {
                if (type == WS_EVT_DATA) onData(client->id(), *static_cast<const AwsFrameInfo*>(arg), data, len);
                else if (type == WS_EVT_DISCONNECT && client->id() == partialClient_) dropPartial();
            });
            server.addHandler(&ws_);
            door_.begin();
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
            // The restart below installs the uploaded image: the moment to set
            // the running firmware aside. It takes seconds, so not in the
            // upload's own callback. Without a copy the upload still counts:
            // whoever sends a file by hand has it to send again.
            if (otaRestart_)
            {
                otaRestart_ = false;
                rollback::beforeRestart([] { app::lamp().render(millis()); }); // the effect goes on
            }
            SettingsAsync::tick();
            ws_.cleanupClients();
            door_.sweep();
            door_.watch();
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

        // Settings' first page, which any address without a handler gets, with
        // our guard in it (PanelGuard.js).
        static void panelPage(AsyncWebServerRequest* r)
        {
            AsyncWebServerResponse* res = r->beginResponse(200, F("text/html"), kPanelPage, sizeof(kPanelPage));
            res->addHeader(F("Content-Encoding"), F("gzip"));
            res->addHeader(F("Cache-Control"), F("no-cache, no-store, must-revalidate"));
            r->send(res);
        }

        // The panel's questions over HTTP: the page itself, and everything else
        // until the page's WebSocket is up. Settings' own handler makes two
        // copies of the page at once, one block each (see PanelReply.h).
        void addPanel()
        {
            server.on("/settings", HTTP_GET, [this](AsyncWebServerRequest* r)
            {
                if (su::hash(given(r, F("action")).c_str()) != su::SH("load")) return reply(r, nullptr);
                if (waiting_ == nullptr && roomForPage()) return reply(r, &page_);
                auto* last = new (std::nothrow) Waiting{r->pause(), millis(), nullptr};
                if (last == nullptr) return busy(r);
                Waiting** end = &waiting_;
                while (*end != nullptr) end = &(*end)->next;
                *end = last;
                os_timer_disarm(&callNext_);
                os_timer_setfn(&callNext_, [](void* panel) { static_cast<SettingsWs*>(panel)->callNext(); }, this);
                os_timer_arm(&callNext_, kCallMs, true);
            });
        }

        // Pages are built one at a time, and only with this much left over for
        // the connections around it. The rest wait here for their turn.
        static constexpr size_t kPageReserve = 6144;
        // Settings fills a piece, hands it over and starts the next one; the
        // buffer keeps room for its longest widget past the end. Half its usual
        // size: over HTTP a piece costs 16 bytes, not a place in a queue of 8.
        static constexpr size_t kPiece = 512;
        static constexpr size_t kPieceHeap = kPiece + 512;
        // Until one has been built; the login page is no measure of the others.
        static constexpr size_t kPageGuess = 4096;
        static constexpr uint32_t kCallMs = 50;
        // The page itself gives up after 2 s and asks again in 3.
        static constexpr uint32_t kPatienceMs = 1800;

        // No more of them than Door lets in.
        struct Waiting
        {
            AsyncWebServerRequestPtr request; // expires if the browser leaves
            uint32_t sinceMs;
            Waiting* next;
        };

        Waiting* waiting_ = nullptr;
        // Runs in the sys context, as all the panel's callbacks do: loop() has
        // the smaller stack.
        os_timer_t callNext_{};
        PanelReply* page_ = nullptr;      // the page on its way
        PanelReply* answering_ = nullptr; // whom Settings is answering just now
        size_t pageSize_ = kPageGuess;    // the last one built

        bool roomForPage() const
        {
            return page_ == nullptr && ESP.getFreeHeap() >= pageSize_ + kPieceHeap + kPageReserve;
        }

        void callNext()
        {
            Waiting* first = waiting_;
            if (first == nullptr) return os_timer_disarm(&callNext_);

            const std::shared_ptr<AsyncWebServerRequest> r = first->request.lock();
            const bool late = millis() - first->sinceMs > kPatienceMs;
            if (r && !late && !roomForPage()) return;
            waiting_ = first->next;
            delete first;
            if (!r) return;
            if (late) busy(r.get());
            else reply(r.get(), &page_);
        }

        void reply(AsyncWebServerRequest* r, PanelReply** turn)
        {
            auto* answer = new (std::nothrow) PanelReply(turn);
            if (answer == nullptr) return busy(r);
            answering_ = answer;
            setPacketSize(kPiece);
            parse(strtoul(given(r, F("auth")).c_str(), nullptr, 16), su::hash(given(r, F("action")).c_str()),
                  strtoul(given(r, F("id")).c_str(), nullptr, 16), given(r, F("value")));
            setPacketSize(1024); // as it was, for the WebSocket
            answering_ = nullptr;
            if (!answer->_sourceValid())
            {
                delete answer;
                return busy(r);
            }
            if (turn != nullptr) pageSize_ = std::max(answer->size(), kPageGuess);
            r->send(answer);
        }

        static void busy(AsyncWebServerRequest* r)
        {
            AsyncWebServerResponse* res = r->beginResponse(503);
            if (res != nullptr) res->addHeader(F("Retry-After"), F("1"));
            r->send(res);
        }

        static String given(AsyncWebServerRequest* r, const __FlashStringHelper* name)
        {
            const AsyncWebParameter* p = r->getParam(name);
            return p != nullptr ? p->value() : String();
        }

        void answer(uint8_t* data, size_t len) override
        {
            if (answering_ != nullptr) answering_->add(data, len);
        }

        // No image is larger than the megabyte it runs from; the form around it
        // adds a few hundred bytes to the request.
        static constexpr size_t kMaxUpload = 0x100000;

        const AsyncWebServerRequest* ota_ = nullptr; // the upload that owns Update
        bool otaDone_ = false;
        bool otaAccepted_ = false; // the answer is out and the restart is due
        const __FlashStringHelper* refused_ = nullptr;
        std::atomic<bool> otaRestart_{false}; // set in the sys context, taken in tick()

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
                        otaRestart_ = true; // before restart(), which tick() acts on too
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
        Door door_{server, ws_};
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

        static constexpr size_t kSpare = 2048;
        static constexpr size_t kUnread = 3;

        void sendWS(uint8_t* data, size_t len, bool broadcast) override
        {
            // The queue's copy is made by a new that restarts the lamp when it
            // fails. A page that misses a value shows the old one until it is
            // changed again or the page is reloaded.
            if (ESP.getMaxFreeBlockSize() < len + kSpare) return;
            if (!broadcast)
            {
                ws_.binary(replyTo_, data, len);
                return;
            }
            // Settings means every open socket, but what it sends are new
            // values, a WiFi password as it is typed among them: only for those
            // whose last message had the password (deliver()), or for everyone,
            // silent or not, when there is none. A page that has left the last
            // ones unread is most likely gone.
            const bool open = authenticate(0);
            const auto shared = std::make_shared<std::vector<uint8_t>>(data, data + len);
            for (AsyncWebSocketClient& c : ws_.getClients())
                if ((open || c._tempObject != nullptr) && c.status() == WS_CONNECTED && c.queueLen() < kUnread)
                    c.binary(shared);
        }
    };
}
