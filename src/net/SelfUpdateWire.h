#pragma once
// The connection the self-update downloads over: plain TCP, or TLS cut down to
// what a store on GitHub Pages needs.
//
// The core's own WiFiClientSecure would do, but it links every cipher BearSSL
// has: about 95 KB of the megabyte the effect modules live in, against 30 here.
//
// THE SERVER IS NOT AUTHENTICATED. Whoever answers can serve what they like,
// over TLS as over plain HTTP; what is served counts only if it carries the
// store's signature (SelfUpdateFlow.h). TLS is here because github.io speaks
// nothing else, not as a protection.

#include <ESP8266WiFi.h>

#include <memory>

#include "StoreUrl.h"

namespace net::update
{
    // The scheme of STORE_URL is the switch: an http store builds without TLS.
    constexpr bool secureUrl(const char* s)
    {
        for (const char* k = "https://"; *k != 0; ++k, ++s)
            if (*s != *k) return false;
        return true;
    }
    constexpr bool kSecure = secureUrl(STORE_URL);

    class Wire
    {
    public:
        Wire();
        ~Wire();

        // Resolves, connects and shakes hands: about a second for TLS. Runs in
        // loop() and yields, but for two spells of ~0.3 s of arithmetic.
        bool open(const char* host, uint16_t port);
        bool isOpen();
        size_t read(uint8_t* to, size_t max);
        bool send(const char* text, size_t len);
        void close();

        // Nothing was even tried: the heap cannot carry the connection now.
        [[nodiscard]] bool outOfMemory() const { return outOfMemory_; }
        // Of BearSSL (BR_ERR_*), 0 if it has no complaint. For the log.
        [[nodiscard]] int tlsError() const { return tlsError_; }

        // The heap a TLS connection takes, second stack included, and what has
        // to stay free next to it for WiFi (docs/memory.md).
        static size_t heapNeeded();

    private:
        struct Tls;

        bool shakeHands(const char* host);
        size_t readTls(uint8_t* to, size_t max);
        bool sendTls(const char* text, size_t len);
        bool pump(); // moves what can be moved; false when the connection is over

        WiFiClient tcp_;
        std::unique_ptr<Tls> tls_;
        bool outOfMemory_ = false;
        int tlsError_ = 0;
    };

    // The most to ask for in one request over TLS. A record has to fit the
    // receive buffer whole, GitHub's servers ignore the extension that asks for
    // small ones (MFLN), and a short answer is the one thing that keeps them
    // short: its header (~800 bytes) and body together stay under kTlsRecord.
    constexpr uint32_t kTlsPiece = 3072;
}
