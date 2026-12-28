#include "Crypto.h"

#include <algorithm>
#include <cstring>

namespace sim
{
    namespace
    {
        constexpr uint32_t kRound[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
        };

        uint32_t rotr(uint32_t v, int n) { return v >> n | v << (32 - n); }

        void block(uint32_t (&h)[8], const uint8_t* p)
        {
            uint32_t w[64];
            for (int i = 0; i < 16; ++i)
                w[i] = uint32_t(p[i * 4]) << 24 | uint32_t(p[i * 4 + 1]) << 16 | uint32_t(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
            for (int i = 16; i < 64; ++i)
                w[i] = w[i - 16] + (rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] +
                    (rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ w[i - 2] >> 10);
            uint32_t v[8];
            std::copy(h, h + 8, v);
            for (int i = 0; i < 64; ++i)
            {
                const uint32_t t1 = v[7] + (rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25)) +
                    ((v[4] & v[5]) ^ (~v[4] & v[6])) + kRound[i] + w[i];
                const uint32_t t2 = (rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22)) +
                    ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
                std::copy_backward(v, v + 7, v + 8);
                v[4] += t1;
                v[0] = t1 + t2;
            }
            for (int i = 0; i < 8; ++i) h[i] += v[i];
        }

        // --- big numbers: 32-bit limbs, least significant first ---
        using Big = std::vector<uint32_t>;

        Big fromBytes(const uint8_t* p, size_t len, size_t limbs)
        {
            Big r(limbs, 0);
            for (size_t i = 0; i < len && i / 4 < limbs; ++i) r[i / 4] |= uint32_t(p[len - 1 - i]) << (8 * (i % 4));
            return r;
        }

        bool less(const Big& a, const Big& b)
        {
            for (size_t i = a.size(); i-- > 0;)
                if (a[i] != b[i]) return a[i] < b[i];
            return false;
        }

        // a = (a + b) mod n, for a, b < n.
        void addMod(Big& a, const Big& b, const Big& n)
        {
            uint64_t carry = 0;
            for (size_t i = 0; i < a.size(); ++i)
            {
                carry += uint64_t(a[i]) + b[i];
                a[i] = uint32_t(carry);
                carry >>= 32;
            }
            if (carry == 0 && less(a, n)) return;
            uint64_t borrow = 0;
            for (size_t i = 0; i < a.size(); ++i)
            {
                const uint64_t d = uint64_t(a[i]) - n[i] - borrow;
                a[i] = uint32_t(d);
                borrow = d >> 63;
            }
        }

        // Bit by bit: slow, and plainly right. A check takes 17 of these.
        Big mulMod(const Big& a, const Big& b, const Big& n)
        {
            Big r(n.size(), 0);
            for (size_t bit = n.size() * 32; bit-- > 0;)
            {
                addMod(r, Big(r), n);
                if (b[bit / 32] >> (bit % 32) & 1) addMod(r, a, n);
            }
            return r;
        }

        // --- just enough DER ---
        struct Der
        {
            const uint8_t* p;
            const uint8_t* end;

            // Opens the next element if it has this tag and moves past it.
            bool take(uint8_t tag, Der& inside)
            {
                if (end - p < 2 || *p != tag) return false;
                const uint8_t* q = p + 1;
                size_t len = *q++;
                if (len & 0x80)
                {
                    size_t bytes = len & 0x7F;
                    if (bytes > 4 || size_t(end - q) < bytes) return false;
                    for (len = 0; bytes > 0; --bytes) len = len << 8 | *q++;
                }
                if (size_t(end - q) < len) return false;
                inside = {q, q + len};
                p = q + len;
                return true;
            }

            bool number(std::vector<uint8_t>& out)
            {
                Der v{};
                if (!take(0x02, v)) return false;
                while (v.p != v.end && *v.p == 0) ++v.p;
                out.assign(v.p, v.end);
                return !out.empty();
            }
        };

        std::vector<uint8_t> unbase64(const std::string& text)
        {
            static const char* const kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::vector<uint8_t> out;
            uint32_t bits = 0;
            int have = 0;
            for (char c : text)
            {
                const char* at = c != 0 ? strchr(kAlphabet, c) : nullptr;
                if (at == nullptr) continue;
                bits = bits << 6 | uint32_t(at - kAlphabet);
                if ((have += 6) >= 8) out.push_back(uint8_t(bits >> (have -= 8)));
            }
            return out;
        }
    }

    Digest sha256(const uint8_t* data, size_t len)
    {
        uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        size_t at = 0;
        for (; len - at >= 64; at += 64) block(h, data + at);
        uint8_t tail[128] = {};
        const size_t rest = len - at;
        if (rest != 0) memcpy(tail, data + at, rest);
        tail[rest] = 0x80;
        const size_t total = rest < 56 ? 64 : 128;
        for (int i = 0; i < 8; ++i) tail[total - 1 - i] = uint8_t(uint64_t(len) * 8 >> (8 * i));
        for (size_t i = 0; i < total; i += 64) block(h, tail + i);
        Digest d;
        for (size_t i = 0; i < d.size(); ++i) d[i] = uint8_t(h[i / 4] >> (24 - 8 * (i % 4)));
        return d;
    }

    std::vector<RsaKey> parsePublicKeys(const std::string& pem)
    {
        std::vector<RsaKey> keys;
        static const std::string kEnd = "PUBLIC KEY-----";
        for (size_t at = 0; (at = pem.find("-----BEGIN ", at)) != std::string::npos;)
        {
            const size_t head = pem.find("-----", at + 11);
            const size_t stop = head == std::string::npos ? head : pem.find("-----END ", head);
            if (stop == std::string::npos) break;
            const bool isPublic = pem.compare(head + 5 - kEnd.size(), kEnd.size(), kEnd) == 0;
            const std::vector<uint8_t> der = unbase64(pem.substr(head + 5, stop - head - 5));
            at = stop + 9;
            if (!isPublic) continue;

            Der outer{der.data(), der.data() + der.size()}, body{}, inner{};
            if (!outer.take(0x30, body)) continue;
            // A "PUBLIC KEY" wraps the pair of numbers: algorithm, then a bit
            // string whose first byte counts its unused bits.
            if (body.p != body.end && *body.p == 0x30)
            {
                Der bits{};
                if (!body.take(0x30, inner) || !body.take(0x03, bits) || bits.p == bits.end) continue;
                ++bits.p;
                if (!bits.take(0x30, body)) continue;
            }
            RsaKey key;
            if (body.number(key.n) && body.number(key.e)) keys.push_back(std::move(key));
        }
        return keys;
    }

    bool verifySignature(const RsaKey& key, const Digest& digest, const uint8_t* signature, size_t len)
    {
        // DigestInfo of SHA-256, RFC 8017, 9.2.
        static constexpr uint8_t kPrefix[] = {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
                                              0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20};
        const size_t info = sizeof(kPrefix) + digest.size();
        if (len != key.n.size() || len < info + 11 || key.e.size() > 4) return false;

        const size_t limbs = (len + 3) / 4;
        const Big n = fromBytes(key.n.data(), len, limbs);
        const Big s = fromBytes(signature, len, limbs);
        if (!less(s, n)) return false;
        uint32_t e = 0;
        for (uint8_t b : key.e) e = e << 8 | b;
        if (e < 3) return false;
        Big r = s;
        for (int bit = 30 - __builtin_clz(e); bit >= 0; --bit)
        {
            r = mulMod(r, r, n);
            if (e >> bit & 1) r = mulMod(r, s, n);
        }

        // The whole padded block is compared, not parsed: parsing it loosely
        // is how forged signatures got through elsewhere.
        std::vector<uint8_t> expected(len, 0xFF);
        expected[0] = 0;
        expected[1] = 1;
        expected[len - info - 1] = 0;
        std::copy(std::begin(kPrefix), std::end(kPrefix), expected.end() - long(info));
        std::copy(digest.begin(), digest.end(), expected.end() - long(digest.size()));
        return r == fromBytes(expected.data(), len, limbs);
    }
}
