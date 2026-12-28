#pragma once
// Was this file made by the store? RSA-3072 over SHA-256, with the BearSSL that
// comes with the Arduino core. Nothing here is about modules: the hash is fed
// as a file arrives, whatever the file is.

#include <bearssl/bearssl_hash.h>

#include <stddef.h>
#include <stdint.h>

namespace modules
{
    constexpr size_t kSignatureSize = 384;
    constexpr size_t kHashSize = 32;

    class FileHash
    {
    public:
        FileHash() { br_sha256_init(&context_); }
        void add(const void* data, size_t len) { br_sha256_update(&context_, data, len); }
        void finish(uint8_t* hash) const { br_sha256_out(&context_, hash); }

    private:
        br_sha256_context context_;
    };

    enum class Signature : uint8_t
    {
        Good,
        Missing,  // zeros: never signed
        Bad,
        NoMemory, // not checked: ask again when the heap has recovered
    };

    // Up to ~1 s without yielding (two keys); from loop() only. Needs 6.2 KB of
    // heap in one piece for the moment, see Signature.cpp.
    Signature checkSignature(const uint8_t* hash, const uint8_t* signature);
}
