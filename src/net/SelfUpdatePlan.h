#pragma once
// What the self-update decides, without the lamp: reading the store's signed
// update file (docs/self-update.md), comparing versions, choosing the day.
// No Arduino, so the host tests see every branch.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "core/Flash.h"

namespace net::update
{
    // --- small readers -------------------------------------------------------

    // A decimal number without sign or leading zeros, up to `max`. Moves s past it.
    constexpr bool readNumber(const char*& s, uint32_t max, uint32_t& out)
    {
        if (*s < '0' || *s > '9') return false;
        if (*s == '0' && s[1] >= '0' && s[1] <= '9') return false;
        uint32_t v = 0;
        for (; *s >= '0' && *s <= '9'; ++s)
        {
            const uint32_t d = uint32_t(*s - '0');
            if (v > (max - d) / 10) return false;
            v = v * 10 + d;
        }
        out = v;
        return true;
    }

    inline bool readHash(const char*& s, uint8_t (&out)[32])
    {
        for (uint8_t i = 0; i < 64; ++i, ++s)
        {
            uint8_t d;
            if (*s >= '0' && *s <= '9') d = uint8_t(*s - '0');
            else if (*s >= 'a' && *s <= 'f') d = uint8_t(*s - 'a' + 10);
            else return false;
            out[i / 2] = uint8_t(i % 2 == 0 ? d << 4 : out[i / 2] | d);
        }
        return true;
    }

    // --- versions ------------------------------------------------------------

    // "2.1.0" as one number that compares the way versions do. 0: not a version.
    using Version = uint32_t;

    constexpr Version parseVersion(const char* s)
    {
        uint32_t major = 0, minor = 0, patch = 0;
        const bool good = readNumber(s, 255, major) && *s++ == '.' && readNumber(s, 4095, minor) && *s++ == '.' &&
                          readNumber(s, 4095, patch) && *s == 0;
        return good ? major << 24 | minor << 12 | patch : 0;
    }

    // --- the update file -----------------------------------------------------

    // Hashed before the text, not sent with it. The same key signs the modules:
    // this way no signature made for one can pass for the other, whatever a
    // module carries inside.
    inline core::Flash signedAs() { return FSTR("SmartLamp update file\n"); }

    constexpr size_t kPathMax = 95;
    constexpr size_t kNoteMax = 160;
    constexpr size_t kLineMax = 255;
    constexpr uint32_t kFileMax = 64 * 1024;
    constexpr uint32_t kFirmwareMax = 0xFF000; // the megabyte it runs from, less the export table

    // Relative to the store and nowhere else: no scheme, no host, no way up.
    // Printable ASCII only, for it goes into a request line as it is.
    inline bool goodPath(const char* s)
    {
        const size_t n = strlen(s);
        if (n == 0 || n > kPathMax || s[0] == '/' || strstr(s, "..") != nullptr) return false;
        for (; *s != 0; ++s)
            if (*s <= ' ' || *s > '~' || *s == ':' || *s == '\\' || *s == '?' || *s == '#') return false;
        return true;
    }

    struct Release
    {
        uint32_t issued = 0;
        uint32_t released = 0;
        Version version = 0;
        uint32_t abi = 0;
        uint32_t size = 0;
        uint8_t sha[32] = {};
        char path[kPathMax + 1] = {};
        char note[kNoteMax + 1] = {};
        bool ownWithdrawn = false; // the version this lamp runs
        bool withdrawn = false;    // the version the file offers: a slip of the store
    };

    // Without initial values: for a local one GCC would keep a copy of the zeros
    // in RAM, all 140 bytes.
    struct ModuleFile
    {
        uint32_t id;
        uint32_t version;
        uint32_t size;
        uint8_t sha[32];
        char path[kPathMax + 1];
    };

    // Which lamp this is, as the file spells it: "1" and "16x16x1".
    struct Self
    {
        Version version;
        core::Flash target;
        core::Flash matrix;
    };

    // Takes the text in pieces of any size, line by line. Nothing it read
    // counts before the signature over the text has been checked.
    class ReleaseReader
    {
    public:
        using OnModule = void (*)(void* context, const Release&, const ModuleFile&);

        explicit ReleaseReader(const Self& self, OnModule onModule = nullptr, void* context = nullptr)
            : self_(self), onModule_(onModule), context_(context)
        {
        }

        void feed(const uint8_t* data, size_t len)
        {
            for (; len > 0; --len, ++data)
            {
                if (*data == '\n')
                {
                    line_[at_] = 0;
                    if (long_) bad_ = true;
                    else line();
                    at_ = 0;
                    long_ = false;
                }
                else if (*data < ' ') bad_ = true; // a zero would hide the rest of the line
                else if (at_ < kLineMax) line_[at_++] = char(*data);
                else long_ = true;
            }
        }

        // The whole text has been fed: is it an update file for this lamp?
        [[nodiscard]] bool complete() const { return !bad_ && at_ == 0 && !long_ && seen_ == kAll; }
        [[nodiscard]] bool otherLamp() const { return other_; }
        [[nodiscard]] const Release& release() const { return r_; }

    private:
        enum : uint16_t
        {
            kKind = 1, kTarget = 2, kMatrix = 4, kIssued = 8, kVersion = 16, kReleased = 32,
            kAbi = 64, kSize = 128, kSha = 256, kPath = 512, kAll = 1023
        };

        void line()
        {
            // Whatever does not begin with this is not an update file at all; a
            // later format may mean something else by the same words.
            if (seen_ == 0)
            {
                if (FSTR("smartlamp-update 1").equals(line_)) seen_ = kKind;
                else bad_ = true;
                return;
            }
            char* value = strchr(line_, ' ');
            if (value == nullptr) return; // unknown
            *value++ = 0;
            const char* v = value;
            const auto key = [this](core::Flash k) { return k.equals(line_); };

            if (key(FSTR("smartlamp-update"))) bad_ = true; // once
            else if (key(FSTR("target"))) takeOwn(kTarget, self_.target.equals(v));
            else if (key(FSTR("matrix"))) takeOwn(kMatrix, self_.matrix.equals(v));
            else if (key(FSTR("issued"))) take(kIssued, readNumber(v, UINT32_MAX, r_.issued) && *v == 0);
            else if (key(FSTR("released"))) take(kReleased, readNumber(v, UINT32_MAX, r_.released) && *v == 0);
            else if (key(FSTR("version"))) take(kVersion, (r_.version = parseVersion(v)) != 0);
            else if (key(FSTR("abi"))) take(kAbi, readNumber(v, UINT32_MAX, r_.abi) && *v == 0);
            else if (key(FSTR("size"))) take(kSize, readNumber(v, kFirmwareMax, r_.size) && *v == 0 && r_.size > 0);
            else if (key(FSTR("sha256"))) take(kSha, readHash(v, r_.sha) && *v == 0);
            else if (key(FSTR("file"))) take(kPath, copyPath(v, r_.path));
            else if (key(FSTR("note"))) copyNote(v);
            else if (key(FSTR("withdrawn")))
            {
                const Version w = parseVersion(v);
                if (w == 0) bad_ = true;
                else if (w == self_.version) r_.ownWithdrawn = true;
                // Both orders: the list may come before the version, but does not.
                if (w != 0 && w == r_.version) r_.withdrawn = true;
            }
            else if (key(FSTR("module"))) module(v);
        }

        void module(const char* v)
        {
            ModuleFile m;
            const bool good = (seen_ & kAbi) != 0 && readNumber(v, UINT32_MAX, m.id) && *v++ == ' ' &&
                              readNumber(v, UINT32_MAX, m.version) && *v++ == ' ' &&
                              readNumber(v, kFileMax, m.size) && *v++ == ' ' && readHash(v, m.sha) && *v++ == ' ' &&
                              copyPath(v, m.path);
            if (!good) bad_ = true;
            else if (onModule_ != nullptr) onModule_(context_, r_, m);
        }

        void take(uint16_t field, bool good)
        {
            // A field given twice is as wrong as a field that does not read.
            if (!good || (seen_ & field) != 0) bad_ = true;
            seen_ |= field;
        }

        void takeOwn(uint16_t field, bool mine)
        {
            other_ |= !mine;
            take(field, mine);
        }

        static bool copyPath(const char* v, char (&out)[kPathMax + 1])
        {
            if (!goodPath(v)) return false;
            strcpy(out, v);
            return true;
        }

        // Shown to the owner: cut between characters, not inside one.
        void copyNote(const char* v)
        {
            size_t n = strlen(v);
            if (n > kNoteMax)
            {
                n = kNoteMax;
                while (n > 0 && (uint8_t(v[n]) & 0xC0) == 0x80) --n;
            }
            memcpy(r_.note, v, n);
            r_.note[n] = 0;
        }

        Self self_;
        OnModule onModule_;
        void* context_;
        Release r_;
        char line_[kLineMax + 1] = {};
        size_t at_ = 0;
        uint16_t seen_ = 0;
        bool long_ = false;
        bool bad_ = false;
        bool other_ = false;
    };

    // --- what to do about it -------------------------------------------------

    // Lamps spread over the week after a release, so that a mistake does not
    // reach all of them at once. From the lamp's id and the version alone: a
    // restart does not move the moment, another version gets another one.
    constexpr uint32_t kSpreadS = 7 * 24 * 3600;

    inline uint32_t updateDelay(uint32_t lampId, Version version)
    {
        uint32_t h = 2166136261u; // FNV-1a, then stirred: its low bits alone are poor
        for (uint8_t i = 0; i < 8; ++i)
        {
            h ^= uint8_t((i < 4 ? lampId : version) >> (8 * (i & 3)));
            h *= 16777619u;
        }
        h ^= h >> 16;
        h *= 0x45D9F3Bu;
        h ^= h >> 16;
        return h % kSpreadS;
    }

    // Then the first night hour, by the lamp's own clock: the picture stands
    // still for nine seconds, and whoever takes that for a fault pulls the plug,
    // which is the one thing the lamp would not survive.
    constexpr uint32_t kDayS = 24 * 3600;
    constexpr uint32_t kNightFrom = 3 * 3600, kNightTo = 5 * 3600;

    // And only a lamp that has been on for some hours without a break: one that
    // is switched on for a while at a time would be switched off in the middle.
    constexpr uint32_t kSteadyS = 3 * 3600;

    // The moment, `from` or later, when it is night. `ofDay` is the local second
    // of the day at `now`, and from >= now.
    inline uint32_t atNight(uint32_t from, uint32_t now, uint32_t ofDay, uint32_t lampId)
    {
        const uint32_t then = (ofDay + (from - now)) % kDayS;
        if (then >= kNightFrom && then < kNightTo) return from;
        // Lamps of one house, and of one time zone, not all in the same minute.
        return from + (kNightFrom + kDayS - then) % kDayS + lampId % 5400;
    }

    // The owner's presence puts things off, but not for ever: a tablet on the
    // wall with the panel open is no reason to stay on a faulty version.
    class Patience
    {
    public:
        static constexpr uint32_t kLimitMs = 24 * 3600 * 1000;

        // To be called all the time; true while things should wait.
        bool wait(uint32_t nowMs, bool inUse)
        {
            if (!inUse) waiting_ = over_ = false;
            else if (!waiting_)
            {
                waiting_ = true;
                sinceMs_ = nowMs;
            }
            else if (nowMs - sinceMs_ >= kLimitMs) over_ = true; // stays, when millis() wraps
            return waiting_ && !over_;
        }

    private:
        uint32_t sinceMs_ = 0;
        bool waiting_ = false, over_ = false;
    };

    enum class Decision : uint8_t
    {
        UpToDate, // nothing newer, or the offered version is itself withdrawn
        Stale,    // older than a file already seen: replayed, or a cache's
        Failed,   // tried before and the lamp still runs another version
        Offered,  // it is there, and installing is up to the owner
        Later,    // its night has not come; `at` says when
        Now,
    };

    struct Situation
    {
        Version running;
        uint32_t lampId;
        uint32_t now;          // Unix time, 0 while the clock is not set
        uint32_t ofDay;        // local second of the day at `now`
        uint32_t newestIssued; // of the update files seen so far
        Version failed;        // the version an update did not get to run, 0 if none
        bool asked;            // the owner pressed the button
        bool automatic;        // the owner lets the lamp install by itself
        uint32_t upS;          // seconds since the lamp was switched on or restarted
    };

    inline Decision decide(const Release& r, const Situation& s, uint32_t& at)
    {
        at = 0;
        if (r.issued < s.newestIssued) return Decision::Stale;
        if (r.withdrawn || r.version == s.running) return Decision::UpToDate;
        // Down only off a version the store has taken back, and it said so
        // under its signature.
        if (r.version < s.running && !r.ownWithdrawn) return Decision::UpToDate;
        if (s.asked) return Decision::Now;
        if (r.version == s.failed) return Decision::Failed;
        if (!s.automatic) return Decision::Offered;
        if (s.now == 0) return Decision::Later; // nobody knows whether it is night
        const uint32_t steady = s.now + (s.upS < kSteadyS ? kSteadyS - s.upS : 0);
        // A week is long for a version taken back, whatever is wrong with it.
        at = r.ownWithdrawn ? 0 : r.released + updateDelay(s.lampId, r.version);
        at = atNight(at < steady ? steady : at, s.now, s.ofDay, s.lampId);
        return at <= s.now ? Decision::Now : Decision::Later;
    }

    // After failures in a row the next try comes later and later: a download
    // that never passes its check must not wear the flash every hour.
    constexpr uint32_t retryHours(uint8_t failures)
    {
        return failures == 0 ? 0 : failures > 5 ? 24 : 1u << (failures - 1);
    }
}
