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
// Header-only and included by WebUi.cpp alone: Settings' headers carry the
// page itself as arrays, and a second translation unit would link them twice.

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <SettingsAsync.h>
#pragma GCC diagnostic pop

#include <new>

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

    private:
        // The largest message the panel sends is a "set" of a password or a
        // name: a 14-byte header and the text. Anything longer is not ours.
        static constexpr size_t kMaxMessage = 256;

        AsyncWebSocket ws_{"/"};
        uint32_t replyTo_ = 0;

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
            replyTo_ = client;
            parseWS(data, len);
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
            if (broadcast) ws_.binaryAll(data, len);
            else ws_.binary(replyTo_, data, len);
        }
    };
}
