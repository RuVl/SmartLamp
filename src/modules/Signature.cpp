#ifdef LAMP_MODULES

#include "Signature.h"

#include <Arduino.h>
#include <StackThunk.h>
#include <bearssl/bearssl_rsa.h>

#include "Keys.h"

// The check needs 3.6 KB of stack and loop() has 4 KB in all, so it runs on
// the core's second stack, which is there for BearSSL. extern "C" because the
// thunk below calls it by name.
extern "C" uint32_t modules_verify(const uint8_t* hash, const uint8_t* signature, uint32_t key)
{
    uint32_t modulus[modules::kSignatureSize / 4]; // BearSSL reads bytes, flash gives words
    memcpy_P(modulus, modules::kKeys[key], sizeof(modulus));
    uint8_t exponent[] = {1, 0, 1};
    const br_rsa_public_key pk{reinterpret_cast<unsigned char*>(modulus), sizeof(modulus), exponent, sizeof(exponent)};
    uint8_t signedHash[modules::kHashSize];
    return br_rsa_i15_pkcs1_vrfy(signature, modules::kSignatureSize, BR_HASH_OID_SHA256, sizeof(signedHash), &pk, signedHash) != 0 &&
           memcmp(signedHash, hash, sizeof(signedHash)) == 0;
}
make_stack_thunk(modules_verify)
extern "C" uint32_t thunk_modules_verify(const uint8_t* hash, const uint8_t* signature, uint32_t key);

namespace modules
{
    namespace
    {
        // _stackSize in the core's StackThunk.cpp, which aborts when it cannot
        // have it, and what WiFi needs left meanwhile (docs/memory.md).
        constexpr size_t kThunkStack = 6200;
        constexpr size_t kHeapLeft = 4096;
    }

    Signature checkSignature(const uint8_t* hash, const uint8_t* signature)
    {
        bool zeros = true;
        for (size_t i = 0; zeros && i < kSignatureSize; ++i) zeros = signature[i] == 0;
        if (zeros) return Signature::Missing;

        if (stack_thunk_get_refcnt() == 0 && // else somebody's TLS has it already
            (ESP.getMaxFreeBlockSize() < kThunkStack + 16 || ESP.getFreeHeap() < kThunkStack + kHeapLeft))
            return Signature::NoMemory;

        stack_thunk_add_ref();
        bool good = false;
        for (uint32_t key = 0; !good && key < kKeyCount; ++key)
        {
            ESP.wdtFeed();
            good = thunk_modules_verify(hash, signature, key) != 0;
        }
        stack_thunk_del_ref();
        return good ? Signature::Good : Signature::Bad;
    }
}

#endif
