#pragma once
// The two primitives behind a module's signature, for the simulator: SHA-256
// and the check of an RSA PKCS#1 v1.5 signature. The lamp uses BearSSL; the
// host gets this small copy instead of a dependency on an installed OpenSSL.
// Checking only, with public data only - nothing here is constant-time.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sim
{
    using Digest = std::array<uint8_t, 32>;

    Digest sha256(const uint8_t* data, size_t len);

    struct RsaKey
    {
        std::vector<uint8_t> n; // big-endian, without leading zeros
        std::vector<uint8_t> e;
    };

    // Every public key of a PEM text ("PUBLIC KEY" or "RSA PUBLIC KEY").
    // Blocks of another kind are skipped; an unreadable one is left out.
    std::vector<RsaKey> parsePublicKeys(const std::string& pem);

    // An RSA signature over the SHA-256 digest, as `openssl dgst -sha256 -sign` makes it.
    bool verifySignature(const RsaKey& key, const Digest& digest, const uint8_t* signature, size_t len);
}
