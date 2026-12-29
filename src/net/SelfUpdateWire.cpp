#ifdef LAMP_MODULES

#include "SelfUpdateWire.h"

#include <StackThunk.h>
#include <bearssl/bearssl.h>

#include <new>

extern "C" {
#include <osapi.h>
}

// The handshake needs more stack than loop() has, so whatever may set it off
// runs on the core's second one. Not the core's own thunks for the same four
// functions: those sit in one object with its ECDSA check, 12 KB of flash.
extern "C" {
void update_recvapp_ack(br_ssl_engine_context* e, size_t len) { br_ssl_engine_recvapp_ack(e, len); }
void update_recvrec_ack(br_ssl_engine_context* e, size_t len) { br_ssl_engine_recvrec_ack(e, len); }
void update_sendapp_ack(br_ssl_engine_context* e, size_t len) { br_ssl_engine_sendapp_ack(e, len); }
void update_sendrec_ack(br_ssl_engine_context* e, size_t len) { br_ssl_engine_sendrec_ack(e, len); }
void thunk_update_recvapp_ack(br_ssl_engine_context* e, size_t len);
void thunk_update_recvrec_ack(br_ssl_engine_context* e, size_t len);
void thunk_update_sendapp_ack(br_ssl_engine_context* e, size_t len);
void thunk_update_sendrec_ack(br_ssl_engine_context* e, size_t len);
}
make_stack_thunk(update_recvapp_ack)
make_stack_thunk(update_recvrec_ack)
make_stack_thunk(update_sendapp_ack)
make_stack_thunk(update_sendrec_ack)

namespace net::update
{
    namespace
    {
        constexpr uint32_t kConnectMs = 8000;
        constexpr uint32_t kHandshakeMs = 15000;

        // The certificate chain of *.github.io comes as one record of 4135
        // bytes, so there are 280 for it to grow. A kilobyte more would come out
        // of the 3 KB that are left while a file is loading.
        constexpr size_t kTlsRecord = 4096;
        constexpr size_t kIn = kTlsRecord + 325; // BearSSL's allowance for a record's own overhead
        constexpr size_t kOut = 512 + 85;        // the least BearSSL accepts; with less the handshake hangs
        constexpr size_t kThunkStack = 6200; // _stackSize in the core's StackThunk.cpp
        constexpr size_t kHeapLeft = 3072;

        const uint16_t kSuites[] = {
            BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
            BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
        };

        // Takes any certificate. The key in it is still read, because the
        // protocol checks the key exchange against it.
        struct AnyCertificate
        {
            const br_x509_class* vtable;
            br_x509_decoder_context decoder;
            bool first;
        };

        AnyCertificate& self(const br_x509_class** c) { return *reinterpret_cast<AnyCertificate*>(c); }

        void startChain(const br_x509_class** c, const char*) { self(c).first = true; }
        void startCert(const br_x509_class** c, uint32_t)
        {
            if (self(c).first) br_x509_decoder_init(&self(c).decoder, nullptr, nullptr, nullptr, nullptr);
        }
        void append(const br_x509_class** c, const unsigned char* data, size_t len)
        {
            if (self(c).first) br_x509_decoder_push(&self(c).decoder, data, len);
        }
        void endCert(const br_x509_class** c) { self(c).first = false; }
        unsigned endChain(const br_x509_class** c) { return unsigned(br_x509_decoder_last_error(&self(c).decoder)); }
        const br_x509_pkey* key(const br_x509_class* const* c, unsigned* usages)
        {
            if (usages != nullptr) *usages = BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN;
            return br_x509_decoder_get_pkey(&reinterpret_cast<AnyCertificate*>(const_cast<const br_x509_class**>(c))->decoder);
        }

        // In flash, like BearSSL's own: read by whole words.
        const br_x509_class kAnyCertificate PROGMEM = {
            sizeof(AnyCertificate), startChain, startCert, append, endCert, endChain, key,
        };

        // With an unauthenticated key the check proves nothing, and the curve's
        // code would cost 10 KB should the store ever get an ECDSA certificate.
        uint32_t anyEcdsa(const br_ec_impl*, const void*, size_t, const br_ec_public_key*, const void*, size_t) { return 1; }
    }

    struct Wire::Tls
    {
        br_ssl_client_context client;
        AnyCertificate certificate;
        uint8_t out[kOut];
        uint8_t in[kIn];

        bool stack = false; // holds the second stack

        void takeStack()
        {
            stack_thunk_add_ref();
            stack = true;
        }
        ~Tls()
        {
            if (stack) stack_thunk_del_ref();
        }
        br_ssl_engine_context* engine() { return &client.eng; }
    };

    Wire::Wire() = default;
    Wire::~Wire() { close(); }

    size_t Wire::heapNeeded() { return sizeof(Tls) + kThunkStack + kHeapLeft; }

    bool Wire::open(const char* host, uint16_t port)
    {
        close();
        tlsError_ = 0;
        outOfMemory_ = false;
        if constexpr (kSecure)
        {
            // Asked beforehand: the second stack aborts when it cannot be had.
            // Two pieces, so the largest block need not hold both.
            const uint32_t block = ESP.getMaxFreeBlockSize();
            outOfMemory_ = ESP.getFreeHeap() < heapNeeded() || block < sizeof(Tls) + 16 ||
                           (block < sizeof(Tls) + kThunkStack + 32 && block < kThunkStack + 16);
            if (outOfMemory_) return false;
        }

        tcp_.setTimeout(kConnectMs);
        if (!tcp_.connect(host, port)) return false;
        tcp_.setNoDelay(true);
        if constexpr (kSecure) return shakeHands(host);
        return true;
    }

    bool Wire::shakeHands(const char* host)
    {
        tls_.reset(new (std::nothrow) Tls);
        if (!tls_ || ESP.getMaxFreeBlockSize() < kThunkStack + 16)
        {
            outOfMemory_ = true;
            close();
            return false;
        }
        tls_->takeStack();

        br_ssl_client_context* c = &tls_->client;
        br_ssl_engine_context* e = tls_->engine();
        br_ssl_client_zero(c);
        br_ssl_engine_set_versions(e, BR_TLS12, BR_TLS12);
        br_ssl_engine_set_suites(e, kSuites, sizeof(kSuites) / sizeof(kSuites[0]));
        br_ssl_engine_set_hash(e, br_sha256_ID, &br_sha256_vtable);
        br_ssl_engine_set_prf_sha256(e, br_tls12_sha256_prf);
        br_ssl_engine_set_chacha20(e, br_chacha20_ct_run);
        br_ssl_engine_set_poly1305(e, br_poly1305_ctmul_run);
        br_ssl_engine_set_chapol(e, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
        br_ssl_engine_set_ec(e, &br_ec_c25519_m15);
        br_ssl_engine_set_rsavrfy(e, br_rsa_i15_pkcs1_vrfy);
        br_ssl_engine_set_ecdsa(e, anyEcdsa);
        tls_->certificate.vtable = &kAnyCertificate;
        br_ssl_engine_set_x509(e, &tls_->certificate.vtable);
        br_ssl_engine_set_buffers_bidi(e, tls_->in, kIn, tls_->out, kOut);
        uint8_t entropy[32];
        os_get_random(entropy, sizeof(entropy));
        br_ssl_engine_inject_entropy(e, entropy, sizeof(entropy));

        if (br_ssl_client_reset(c, host, 0) != 0)
        {
            const uint32_t startMs = millis();
            while (pump() && millis() - startMs < kHandshakeMs)
            {
                if ((br_ssl_engine_current_state(e) & BR_SSL_SENDAPP) != 0) return true;
                delay(1);
            }
        }
        tlsError_ = br_ssl_engine_last_error(e);
        close();
        return false;
    }

    bool Wire::pump()
    {
        br_ssl_engine_context* e = tls_->engine();
        while (true)
        {
            const unsigned state = br_ssl_engine_current_state(e);
            if ((state & BR_SSL_CLOSED) != 0) return false;
            size_t len = 0;
            if ((state & BR_SSL_SENDREC) != 0 && tcp_.availableForWrite() > 0)
            {
                const uint8_t* from = br_ssl_engine_sendrec_buf(e, &len);
                const size_t room = size_t(tcp_.availableForWrite());
                len = tcp_.write(from, len < room ? len : room);
                if (len == 0) return false;
                thunk_update_sendrec_ack(e, len);
                continue;
            }
            if ((state & BR_SSL_RECVREC) != 0 && tcp_.available() > 0)
            {
                uint8_t* to = br_ssl_engine_recvrec_buf(e, &len);
                const int got = tcp_.read(to, len);
                if (got <= 0) return false;
                thunk_update_recvrec_ack(e, size_t(got));
                yield(); // a step of the handshake is a quarter of a second: let a frame out
                continue;
            }
            // Nothing to do just now; over, if nothing can come any more.
            return tcp_.connected() != 0;
        }
    }

    bool Wire::isOpen()
    {
        if constexpr (!kSecure) return tcp_.connected() != 0; // counts unread bytes in
        else if (!tls_) return false;
        else return pump() || (br_ssl_engine_current_state(tls_->engine()) & BR_SSL_RECVAPP) != 0;
    }

    size_t Wire::read(uint8_t* to, size_t max)
    {
        if constexpr (!kSecure)
        {
            if (tcp_.available() <= 0) return 0;
            const int got = tcp_.read(to, max);
            return got > 0 ? size_t(got) : 0;
        }
        else return readTls(to, max);
    }

    size_t Wire::readTls(uint8_t* to, size_t max)
    {
        if (!tls_) return 0;
        br_ssl_engine_context* e = tls_->engine();
        if ((br_ssl_engine_current_state(e) & BR_SSL_RECVAPP) == 0) pump();
        if ((br_ssl_engine_current_state(e) & BR_SSL_RECVAPP) == 0) return 0;
        size_t len = 0;
        const uint8_t* from = br_ssl_engine_recvapp_buf(e, &len);
        if (len > max) len = max;
        memcpy(to, from, len);
        thunk_update_recvapp_ack(e, len);
        return len;
    }

    bool Wire::send(const char* text, size_t len)
    {
        if constexpr (!kSecure) return tcp_.write(reinterpret_cast<const uint8_t*>(text), len) == len;
        else return sendTls(text, len);
    }

    bool Wire::sendTls(const char* text, size_t len)
    {
        if (!tls_) return false;
        br_ssl_engine_context* e = tls_->engine();
        if (!pump() || (br_ssl_engine_current_state(e) & BR_SSL_SENDAPP) == 0) return false;
        size_t room = 0;
        uint8_t* to = br_ssl_engine_sendapp_buf(e, &room);
        if (room < len) return false; // a request fits an empty buffer; it was not empty
        memcpy(to, text, len);
        thunk_update_sendapp_ack(e, len);
        br_ssl_engine_flush(e, 0);
        return pump();
    }

    void Wire::close()
    {
        // Without TLS's own goodbye: nobody here relies on where a file ends,
        // its length is known.
        if constexpr (kSecure)
            if (tls_)
        {
            tlsError_ = br_ssl_engine_last_error(tls_->engine());
            tls_.reset();
        }
        tcp_.abort();
    }
}

#endif
