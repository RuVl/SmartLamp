// Host tests for the self-update (src/net/SelfUpdatePlan.h, SelfUpdateFlow.h):
// what the lamp believes, when it goes, and that a connection cut, a flash
// write refused or a file replaced at any step leaves it as it was.

#include <unity.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "net/SelfUpdateFlow.h"
#include "net/SelfUpdatePicture.h"

using namespace net::update;

void setUp() {}
void tearDown() {}

namespace
{
    using Bytes = std::vector<uint8_t>;

    constexpr uint32_t kDay = 24 * 3600;
    constexpr uint32_t kReleased = 1798400000;
    constexpr uint32_t kHalfPastThree = 3 * 3600 + 1800;
    const Self kSelf{0, FSTR("1"), FSTR("16x16x1")};

    // Not SHA-256: any function of all the bytes in their order will do here.
    struct Hash
    {
        uint64_t h[4];
        void start() { for (int i = 0; i < 4; ++i) h[i] = 0xCBF29CE484222325ull + uint64_t(i); }
        void add(const uint8_t* d, size_t n)
        {
            for (; n > 0; --n, ++d) for (auto& x : h) x = (x ^ *d) * 0x100000001B3ull;
        }
        void end(uint8_t (&out)[32]) const { memcpy(out, h, 32); }
    };

    std::string hex(const Bytes& data)
    {
        Hash h;
        h.start();
        h.add(data.data(), data.size());
        uint8_t out[32];
        h.end(out);
        std::string s;
        for (const uint8_t b : out)
        {
            s += "0123456789abcdef"[b >> 4];
            s += "0123456789abcdef"[b & 15];
        }
        return s;
    }

    Bytes bytes(const std::string& s) { return Bytes(s.begin(), s.end()); }

    Bytes noise(size_t n, uint8_t seed)
    {
        Bytes b(n);
        uint32_t x = seed + 1u;
        for (auto& v : b) v = uint8_t((x = x * 1103515245u + 12345u) >> 16);
        return b;
    }

    // What tools/store.py makes, with a signature the fake board knows.
    Bytes sign(const std::string& text, const std::string& what = "SmartLamp update file\n")
    {
        Bytes out = bytes(text);
        Hash h;
        h.start();
        if (!what.empty()) h.add(reinterpret_cast<const uint8_t*>(what.data()), what.size());
        h.add(out.data(), out.size());
        uint8_t digest[32];
        h.end(digest);
        for (size_t i = 0; i < kSignature; ++i) out.push_back(uint8_t(digest[i % 32] ^ 0x5A));
        return out;
    }

    struct Lamp final : Board
    {
        // --- the store ---
        std::map<std::string, Bytes> files;
        std::string moved; // non-empty: every request is redirected
        bool ranges = true;
        bool reachable = true;
        uint32_t piece = 700;
        // Bytes the store still sends on this and later connections before the
        // cut; the connection after that is good again unless `dead`.
        long cutAfter = -1;
        bool dead = false;
        long sent = 0;
        std::map<std::string, Bytes> replaceAt; // `cutAfter` also swaps files in

        // --- the lamp ---
        uint32_t installedAbi = 1, newAbiNeeds = 0;
        Situation s{parseVersion("2.0.9"), 0xF3B614, kReleased + 8 * kDay, kHalfPastThree, 0, 0, false, true, kDay};
        bool used = false;
        long failWrite = -1, writes = 0;
        int noMemory = 0;
        bool flashLies = false;

        // --- what happened ---
        std::vector<ModuleFile> wanted;
        std::map<int, Bytes> stagedModules;
        Bytes stagedFirmware;
        int target = -2;
        bool lightOn = false;
        int connections = 0, lights = 0;

        bool openNow = false;
        std::string out;
        size_t outAt = 0;
        Hash hash;

        bool open() override
        {
            if (!reachable) return false;
            ++connections;
            openNow = true;
            out.clear();
            outAt = 0;
            return true;
        }
        bool isOpen() override { return openNow || outAt < out.size(); }
        void close() override { openNow = false; out.clear(); outAt = 0; }
        uint32_t pieceMax() override { return piece; }

        bool ask(const char* path, uint32_t from, uint32_t to) override
        {
            if (!openNow) return false;
            const auto f = files.find(path);
            std::string head;
            if (!moved.empty()) head = "HTTP/1.1 301 Moved Permanently\r\nLocation: " + moved + "\r\nContent-Length: 0\r\n\r\n";
            else if (f == files.end()) head = "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n\r\nnot found";
            else
            {
                const Bytes& b = f->second;
                const size_t end = !ranges || to == 0 || to > b.size() ? b.size() : to;
                const size_t begin = ranges ? from : 0;
                head = ranges ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
                head += "Server: GitHub.com\r\nX-Long: " + std::string(200, 'x') + "\r\ncontent-length: " + std::to_string(end - begin) + "\r\n";
                if (ranges)
                    head += "Content-Range: bytes " + std::to_string(begin) + "-" + std::to_string(end - 1) + "/" +
                            std::to_string(b.size()) + "\r\n";
                head += "\r\n";
                head.append(b.begin() + long(begin), b.begin() + long(end));
            }
            out += head;
            return true;
        }

        size_t read(uint8_t* to, size_t max) override
        {
            size_t n = std::min({max, out.size() - outAt, size_t(333)});
            if (cutAfter >= 0 && sent + long(n) >= cutAfter)
            {
                n = size_t(cutAfter - sent);
                memcpy(to, out.data() + outAt, n);
                sent += long(n);
                close();
                cutAfter = -1;
                if (dead) reachable = false;
                for (auto& [name, data] : replaceAt) files[name] = data;
                return n;
            }
            memcpy(to, out.data() + outAt, n);
            outAt += n;
            sent += long(n);
            return n;
        }

        void hashStart() override { hash.start(); }
        void hashAdd(const uint8_t* d, size_t n) override { hash.add(d, n); }
        void hashEnd(uint8_t (&o)[32]) override { hash.end(o); }
        Error verify(const uint8_t (&h)[32], const uint8_t* sig) override
        {
            if (noMemory > 0) { --noMemory; return Error::NoMemory; }
            for (size_t i = 0; i < kSignature; ++i) if (sig[i] != uint8_t(h[i % 32] ^ 0x5A)) return Error::BadSignature;
            return Error::None;
        }

        void consider(const Release& r, const ModuleFile& m) override
        {
            if (r.abi != installedAbi && (m.id == 11 || m.id == 22)) wanted.push_back(m);
        }
        uint8_t modules() override { return uint8_t(wanted.size()); }
        bool module(uint8_t i, ModuleFile& m) override { m = wanted[i]; return true; }
        bool stageModule(uint8_t i, uint32_t) override { target = i; stagedModules[i].clear(); return true; }
        bool noStage = false; // Update got no buffer
        bool stageFirmware(uint32_t) override { if (noStage) return false; target = -1; stagedFirmware.clear(); return true; }
        bool write(const uint8_t* d, size_t n) override
        {
            if (writes++ == failWrite) return false;
            Bytes& b = target == -1 ? stagedFirmware : stagedModules[target];
            b.insert(b.end(), d, d + n);
            return true;
        }
        bool readFirmware(uint32_t at, uint8_t* to, size_t n) override
        {
            if (at + n > stagedFirmware.size()) return false;
            memcpy(to, stagedFirmware.data() + at, n);
            if (flashLies && at == 1024) to[5] ^= 1;
            return true;
        }
        void drop() override { wanted.clear(); stagedModules.clear(); stagedFirmware.clear(); }
        bool noRoom = false;
        bool tight() override { return noRoom && !lightOn; }
        void light(bool on) override { lightOn = on; ++lights; }
        void situation(Situation& o) override { o = s; }
        long usedAfter = -1; // writes: somebody comes while it is loading
        bool inUse() override { return used || (usedAfter >= 0 && writes > usedAfter); }
    };

    struct Offer
    {
        std::string version = "2.1.0", extra, target = "1", matrix = "16x16x1";
        uint32_t issued = kReleased + 100, abi = 1;
    };

    void publish(Lamp& lamp, const Offer& o = {})
    {
        const Bytes fw = noise(20000, 1), m1 = noise(1500, 2), m2 = noise(2700, 3), m3 = noise(900, 4);
        lamp.files["firmware/2.1.0.bin"] = fw;
        lamp.files["modules/A-2.slm"] = m1;
        lamp.files["modules/B-1.slm"] = m2;
        lamp.files["modules/C-1.slm"] = m3;
        std::string t = "smartlamp-update 1\ntarget " + o.target + "\nmatrix " + o.matrix + "\nissued " + std::to_string(o.issued) +
                        "\nversion " + o.version + "\nreleased " + std::to_string(kReleased) + "\nabi " + std::to_string(o.abi) +
                        "\nsize 20000\nsha256 " + hex(fw) + "\nfile firmware/2.1.0.bin\nnote Стало лучше.\nfuture something new\n" + o.extra;
        t += "module 11 2 1500 " + hex(m1) + " modules/A-2.slm\n";
        t += "module 33 1 900 " + hex(m3) + " modules/C-1.slm\n";
        t += "module 22 1 2700 " + hex(m2) + " modules/B-1.slm\n";
        lamp.files["update-1.slu"] = sign(t);
    }

    struct Run
    {
        Outcome outcome;
        Decision decision;
        Error error;
        uint32_t ms, due;
        bool trusted;
        std::string note;
    };

    Run run(Lamp& lamp, uint32_t startMs = 0xFFFFF000u) // across the wrap of millis()
    {
        Flow flow(lamp, Self{lamp.s.running, kSelf.target, kSelf.matrix});
        uint32_t now = startMs;
        flow.start(now);
        Outcome o;
        do now += 5, o = flow.step(now);
        while (o == Outcome::Working && now - startMs < 3600000);
        return {o, flow.decision(), flow.error(), now - startMs, flow.due(), flow.trusted(), flow.release().note};
    }

    void assertUntouched(const Lamp& lamp)
    {
        TEST_ASSERT_FALSE(lamp.lightOn); // the panel is back
        TEST_ASSERT_TRUE(lamp.stagedFirmware.empty());
        TEST_ASSERT_TRUE(lamp.wanted.empty());
    }

    Release offered(const char* version, uint32_t issued = 100)
    {
        Release r;
        r.version = parseVersion(version);
        r.issued = issued;
        r.released = kReleased;
        return r;
    }
}

// --- versions, the day, the decision --------------------------------------------

void test_versions_compare_as_numbers()
{
    TEST_ASSERT_TRUE(parseVersion("2.0.9") < parseVersion("2.0.10"));
    TEST_ASSERT_TRUE(parseVersion("2.10.0") > parseVersion("2.9.4095"));
    TEST_ASSERT_TRUE(parseVersion("10.0.0") > parseVersion("9.4095.4095"));
    for (const char* bad : {"", "2", "2.1", "2.1.", "2.1.0.", "2.1.0-dev", " 2.1.0", "2.01.0", "2.1.4096", "256.0.0", "0.0.0", "v2.1.0"})
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, parseVersion(bad), bad);
}

void test_the_day_is_the_lamps_own_and_does_not_move()
{
    const Version v = parseVersion("2.1.0"), w = parseVersion("2.1.1");
    int perDay[7] = {}, moved = 0;
    for (uint32_t i = 0; i < 7000; ++i)
    {
        const uint32_t id = 0xF30000 + i * 7; // ids of one batch are close to each other
        const uint32_t d = updateDelay(id, v);
        TEST_ASSERT_EQUAL_UINT32(d, updateDelay(id, v));
        TEST_ASSERT_TRUE(d < kSpreadS);
        ++perDay[d / kDay];
        moved += updateDelay(id, w) / kDay != d / kDay;
    }
    for (const int n : perDay) TEST_ASSERT_INT_WITHIN(150, 1000, n);
    TEST_ASSERT_INT_WITHIN(200, 6000, moved); // the unlucky first ones are not always the same lamps
}

void test_decisions()
{
    uint32_t at = 0;
    Situation s{parseVersion("2.0.9"), 1234, kReleased + 8 * kDay, kHalfPastThree, 100, 0, false, true, kDay};
    const auto d = [&](const Release& r) { return decide(r, s, at); };

    TEST_ASSERT_TRUE(d(offered("2.1.0")) == Decision::Now);
    TEST_ASSERT_TRUE(d(offered("2.0.9")) == Decision::UpToDate);
    TEST_ASSERT_TRUE(d(offered("2.0.8")) == Decision::UpToDate); // an old one is not an update
    TEST_ASSERT_TRUE(d(offered("2.1.0", 99)) == Decision::Stale); // replayed
    s.asked = true;
    TEST_ASSERT_TRUE(d(offered("2.0.8")) == Decision::UpToDate); // not even when asked
    TEST_ASSERT_TRUE(d(offered("2.1.0", 99)) == Decision::Stale);
    s.asked = false;

    s.now = kReleased + updateDelay(s.lampId, parseVersion("2.1.0")) - 1;
    TEST_ASSERT_TRUE(d(offered("2.1.0")) == Decision::Later);
    TEST_ASSERT_EQUAL_UINT32(s.now + 1, at); // which is at night, too
    s.asked = true;
    TEST_ASSERT_TRUE(d(offered("2.1.0")) == Decision::Now);
    s.asked = false;
    s.now = 0; // the clock is not set: wait for it
    TEST_ASSERT_TRUE(d(offered("2.1.0")) == Decision::Later);

    s.now = kReleased + 8 * kDay;
    s.failed = parseVersion("2.1.0");
    TEST_ASSERT_TRUE(d(offered("2.1.0")) == Decision::Failed);
    TEST_ASSERT_TRUE(d(offered("2.1.1")) == Decision::Now);
    s.failed = 0;

    Release r = offered("2.0.8");
    r.ownWithdrawn = true; // the one way down
    TEST_ASSERT_TRUE(d(r) == Decision::Now);
    r = offered("2.1.0");
    r.ownWithdrawn = true; // no week for a lamp that runs a version taken back
    s.now = kReleased;
    TEST_ASSERT_TRUE(d(r) == Decision::Now);
    s.ofDay = 12 * 3600; // but the night all the same, if the lamp knows when it is
    TEST_ASSERT_TRUE(d(r) == Decision::Later);
    TEST_ASSERT_TRUE(at >= s.now + 15 * 3600 && at < s.now + 17 * 3600);
    s.asked = true;
    TEST_ASSERT_TRUE(d(r) == Decision::Now);
    s.asked = false;
    s.now = 0; // may be broad daylight
    TEST_ASSERT_TRUE(d(r) == Decision::Later);
    s.asked = true;
    TEST_ASSERT_TRUE(d(r) == Decision::Now);
    s.asked = false;
    s.now = kReleased;
    s.ofDay = kHalfPastThree;
    s.automatic = false; // the switch is off: the owner is told, nothing more
    TEST_ASSERT_TRUE(d(r) == Decision::Offered);
    TEST_ASSERT_TRUE(d(offered("2.1.0")) == Decision::Offered);
    TEST_ASSERT_TRUE(d(offered("2.0.9")) == Decision::UpToDate);
    s.automatic = true;
    r = offered("2.1.0");
    r.withdrawn = true;
    TEST_ASSERT_TRUE(d(r) == Decision::UpToDate);
}

void test_installs_at_night()
{
    // Whatever the hour and the lamp, the moment is at night, at most a day off,
    // and does not move when the lamp looks again on the way there.
    for (uint32_t now = 0; now < kDay; now += 611)
        for (const uint32_t wait : {0u, 5u, 40000u, 500000u})
            for (const uint32_t id : {0u, 5399u, 0xF3B614u})
            {
                const uint32_t t = kReleased + now, at = atNight(t + wait, t, now, id);
                const uint32_t hour = (now + (at - t)) % kDay;
                TEST_ASSERT_TRUE(at >= t + wait && at < t + wait + kDay + 5400);
                TEST_ASSERT_TRUE(hour >= kNightFrom && hour < kNightTo);
                TEST_ASSERT_EQUAL_UINT32(at, atNight(at, at, hour, id));
            }
}

void test_installs_only_after_hours_without_a_break()
{
    uint32_t at = 0;
    Situation s{parseVersion("2.0.9"), 1234, kReleased + 8 * kDay, kHalfPastThree, 100, 0, false, true, 0};
    Release taken = offered("2.1.0");
    taken.ownWithdrawn = true;
    for (const Release& r : {offered("2.1.0"), taken}) // a version taken back is no exception
    {
        s.upS = kSteadyS;
        TEST_ASSERT_TRUE(decide(r, s, at) == Decision::Now);
        s.upS = kSteadyS - 1; // a second short: the same night
        TEST_ASSERT_TRUE(decide(r, s, at) == Decision::Later);
        TEST_ASSERT_EQUAL_UINT32(s.now + 1, at);
        s.upS = 60; // the three hours end after five: the next night
        TEST_ASSERT_TRUE(decide(r, s, at) == Decision::Later);
        TEST_ASSERT_TRUE(at > s.now + 20 * 3600 && at < s.now + 26 * 3600);
        s.asked = true; // whoever presses the button is there
        TEST_ASSERT_TRUE(decide(r, s, at) == Decision::Now);
        s.asked = false;
    }

    // Switched on at any hour, and left on: never before three hours have
    // passed, never by day, and at the promised moment indeed.
    for (uint32_t ofDay = 0; ofDay < kDay; ofDay += 977)
    {
        s.ofDay = ofDay;
        s.upS = 0;
        s.now = kReleased + 8 * kDay;
        TEST_ASSERT_TRUE(decide(taken, s, at) == Decision::Later);
        const uint32_t wait = at - s.now, then = (ofDay + wait) % kDay;
        TEST_ASSERT_TRUE(wait >= kSteadyS && wait < kSteadyS + kDay + 5400);
        TEST_ASSERT_TRUE(then >= kNightFrom && then < kNightTo);
        s.now += wait, s.upS = wait, s.ofDay = then;
        TEST_ASSERT_TRUE(decide(taken, s, at) == Decision::Now);
    }
}

void test_the_owner_puts_it_off_for_a_day_at_most()
{
    Patience p;
    uint32_t now = 0xFFFF0000u; // across the wrap
    TEST_ASSERT_FALSE(p.wait(now, false));
    const uint32_t start = now;
    for (; now - start < Patience::kLimitMs; now += 60000) TEST_ASSERT_TRUE(p.wait(now, true));
    for (int i = 0; i < 60 * 24 * 60; ++i, now += 60000) TEST_ASSERT_FALSE(p.wait(now, true)); // sixty days on
    TEST_ASSERT_FALSE(p.wait(now, false));
    TEST_ASSERT_TRUE(p.wait(now, true)); // somebody came back
}

void test_the_last_picture_is_left_standing()
{
    static CRGB pixels[256];
    static uint16_t map[256];
    core::Geometry g{};
    g.width = g.height = 16;
    for (uint16_t i = 0; i < 256; ++i) map[i] = i;
    const core::Frame f(pixels, map, g);
    uint32_t ms = 0;
    while (drawGoodbye(f, ms) && ms < 60000) ms += 16;
    TEST_ASSERT_TRUE(ms > 5000 && ms < 13000);
    int top = 0, bottom = 0;
    for (uint8_t y = 0; y < 16; ++y)
        for (uint8_t x = 0; x < 16; ++x) (y < 8 ? bottom : top) += bool(f.at(x, y));
    TEST_ASSERT_EQUAL_INT(0, bottom); // the text has gone, not stopped in the middle of a word
    TEST_ASSERT_EQUAL_INT(64, top);
}

void test_paths_stay_inside_the_store()
{
    TEST_ASSERT_TRUE(goodPath("firmware/2.1.0.bin"));
    for (const char* bad : {"", "/etc", "../x", "a/../b", "http://x/y", "a b", "a\nb", "a?b", "a#b", "\xD0\xB0"})
        TEST_ASSERT_FALSE_MESSAGE(goodPath(bad), bad);
}

// --- the update file ----------------------------------------------------------------

void test_the_update_file_is_read()
{
    Lamp lamp;
    Offer o;
    o.extra = "withdrawn 2.0.9\nwithdrawn 1.0.0\n";
    publish(lamp, o);
    const Bytes& f = lamp.files["update-1.slu"];
    for (const size_t cut : {1, 7, 100, 5000})
    {
        int modules = 0;
        ReleaseReader r(Self{parseVersion("2.0.9"), FSTR("1"), FSTR("16x16x1")},
                        [](void* n, const Release& rel, const ModuleFile& m)
                        {
                            ++*static_cast<int*>(n);
                            TEST_ASSERT_EQUAL_UINT32(1, rel.abi);
                            TEST_ASSERT_TRUE(m.size >= 900);
                        }, &modules);
        for (size_t i = 0; i < f.size() - kSignature; i += cut) r.feed(&f[i], std::min(cut, f.size() - kSignature - i));
        TEST_ASSERT_TRUE(r.complete());
        TEST_ASSERT_EQUAL_INT(3, modules);
        TEST_ASSERT_TRUE(r.release().ownWithdrawn);
        TEST_ASSERT_FALSE(r.release().withdrawn);
        TEST_ASSERT_EQUAL_UINT32(20000, r.release().size);
        TEST_ASSERT_EQUAL_STRING("firmware/2.1.0.bin", r.release().path);
        TEST_ASSERT_EQUAL_STRING("Стало лучше.", r.release().note);
    }
}

void test_a_line_missing_twice_or_wrong_spoils_the_file()
{
    Lamp lamp;
    publish(lamp);
    const Bytes& f = lamp.files["update-1.slu"];
    const std::string good(f.begin(), f.end() - long(kSignature));
    const auto reads = [](const std::string& t)
    {
        ReleaseReader r(kSelf);
        r.feed(reinterpret_cast<const uint8_t*>(t.data()), t.size());
        return r.complete();
    };
    TEST_ASSERT_TRUE(reads(good));
    for (const char* key : {"smartlamp-update", "target", "matrix", "issued", "version", "released", "abi", "size", "sha256", "file"})
    {
        const size_t a = good.find(std::string(key) + " "), b = good.find('\n', a) + 1;
        TEST_ASSERT_FALSE_MESSAGE(reads(good.substr(0, a) + good.substr(b)), key);
        TEST_ASSERT_FALSE_MESSAGE(reads(good.substr(0, b) + good.substr(a)), key);
        TEST_ASSERT_FALSE_MESSAGE(reads(good.substr(0, b - 1) + "x" + good.substr(b - 1)) && std::string(key) != "file", key);
    }
    TEST_ASSERT_FALSE(reads(good + std::string(300, 'a') + "\n"));
    TEST_ASSERT_FALSE(reads(good + "module 1 2 3\n"));
    TEST_ASSERT_FALSE(reads(good.substr(0, good.size() - 1))); // the last line is not finished
}

void test_a_module_does_not_pass_for_an_update_file()
{
    // The same key signs both. A module may carry any text, its own first
    // "line" is the header up to the first 0x0A.
    Lamp lamp;
    publish(lamp);
    const Bytes file = lamp.files["update-1.slu"];
    const std::string good(file.begin(), file.end() - long(kSignature));
    const std::string header("SLM\x02\x00\x01\x10\x10", 8);
    for (const std::string& t : {header + "\n" + good, header + std::string(40, '\0') + "\n" + good, "\n" + good, "unknown\n" + good,
                                 "smartlamp-update 2\n" + good.substr(good.find('\n') + 1), " " + good,
                                 good + std::string("a\0b\n", 4), "smartlamp-update 1" + std::string(1, '\0') + good.substr(18)})
    {
        ReleaseReader r(kSelf);
        r.feed(reinterpret_cast<const uint8_t*>(t.data()), t.size());
        TEST_ASSERT_FALSE(r.complete());
        lamp.files["update-1.slu"] = sign(t); // even signed as an update file
        TEST_ASSERT_TRUE(run(lamp).error == Error::BadFile);
        assertUntouched(lamp);
    }
    lamp.files["update-1.slu"] = sign(good, ""); // a good text signed the way a module is
    TEST_ASSERT_TRUE(run(lamp).error == Error::BadSignature);
    lamp.files["update-1.slu"] = sign(good);
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::Ready);
}

// --- the whole way ---------------------------------------------------------------------

void test_an_update_goes_through()
{
    Lamp lamp;
    publish(lamp);
    const Run r = run(lamp);
    TEST_ASSERT_TRUE(r.outcome == Outcome::Ready);
    TEST_ASSERT_TRUE(lamp.stagedFirmware == lamp.files["firmware/2.1.0.bin"]);
    TEST_ASSERT_TRUE(lamp.stagedModules.empty()); // same ABI: the modules stay as they are
    TEST_ASSERT_EQUAL_INT(1, lamp.lights);
}

void test_a_new_abi_brings_the_installed_modules()
{
    Lamp lamp;
    Offer o;
    o.abi = 2;
    publish(lamp, o);
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::Ready);
    TEST_ASSERT_EQUAL_INT(2, int(lamp.stagedModules.size()));
    TEST_ASSERT_TRUE(lamp.stagedModules[0] == lamp.files["modules/A-2.slm"]);
    TEST_ASSERT_TRUE(lamp.stagedModules[1] == lamp.files["modules/B-1.slm"]);
}

void test_whole_files_when_the_server_has_no_ranges_or_no_limit()
{
    for (const bool ranges : {true, false})
    {
        Lamp lamp;
        publish(lamp);
        lamp.ranges = ranges;
        lamp.piece = 0;
        lamp.cutAfter = 9000; // without ranges the rest is found by skipping
        TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::Ready);
        TEST_ASSERT_TRUE(lamp.stagedFirmware == lamp.files["firmware/2.1.0.bin"]);
    }
}

void test_a_cut_anywhere_is_resumed()
{
    Lamp probe;
    Offer o;
    o.abi = 2;
    publish(probe, o);
    run(probe);
    for (long cut = 0; cut < probe.sent; cut += 37)
    {
        Lamp lamp;
        publish(lamp, o);
        lamp.cutAfter = cut;
        TEST_ASSERT_TRUE_MESSAGE(run(lamp).outcome == Outcome::Ready, std::to_string(cut).c_str());
        TEST_ASSERT_TRUE(lamp.stagedFirmware == lamp.files["firmware/2.1.0.bin"]);
        TEST_ASSERT_TRUE(lamp.stagedModules[1] == lamp.files["modules/B-1.slm"]);
    }
}

void test_the_internet_gone_anywhere_changes_nothing()
{
    Lamp probe;
    Offer o;
    o.abi = 2;
    publish(probe, o);
    run(probe);
    for (long cut = 0; cut < probe.sent; cut += 211)
    {
        Lamp lamp;
        publish(lamp, o);
        lamp.cutAfter = cut;
        lamp.dead = true;
        const Run r = run(lamp);
        TEST_ASSERT_TRUE(r.outcome == Outcome::Failed);
        TEST_ASSERT_TRUE(r.error == Error::NoConnection);
        TEST_ASSERT_TRUE(r.ms < 90000); // the panel is not away for long
        assertUntouched(lamp);
    }
    Lamp lamp; // never there at all
    lamp.reachable = false;
    TEST_ASSERT_TRUE(run(lamp).error == Error::NoConnection);
    assertUntouched(lamp);
    TEST_ASSERT_EQUAL_INT(0, lamp.lights); // the panel never went away
}

void test_a_flash_write_refused_anywhere_changes_nothing()
{
    Lamp probe;
    Offer o;
    o.abi = 2;
    publish(probe, o);
    run(probe);
    for (long n = 0; n < probe.writes; ++n)
    {
        Lamp lamp;
        publish(lamp, o);
        lamp.failWrite = n;
        TEST_ASSERT_TRUE(run(lamp).error == Error::Flash);
        assertUntouched(lamp);
    }
    Lamp lamp;
    publish(lamp);
    lamp.flashLies = true;
    TEST_ASSERT_TRUE(run(lamp).error == Error::Changed);
    assertUntouched(lamp);
}

void test_what_is_not_the_stores_is_refused()
{
    // One bit anywhere in the update file, signature included.
    Lamp probe;
    publish(probe);
    for (size_t i = 0; i < probe.files["update-1.slu"].size(); i += 13)
    {
        Lamp lamp;
        publish(lamp);
        lamp.files["update-1.slu"][i] ^= 4;
        const Run r = run(lamp);
        TEST_ASSERT_TRUE(r.error == Error::BadSignature);
        TEST_ASSERT_FALSE(r.trusted);
        assertUntouched(lamp);
    }
    for (const char* name : {"firmware/2.1.0.bin", "modules/B-1.slm"})
    {
        Lamp lamp;
        Offer o;
        o.abi = 2;
        publish(lamp, o);
        lamp.files[name][777] ^= 1; // the right size, the wrong bytes
        TEST_ASSERT_TRUE(run(lamp).error == Error::Changed);
        assertUntouched(lamp);
        publish(lamp, o);
        lamp.files[name].push_back(0);
        TEST_ASSERT_TRUE(run(lamp).error == Error::Changed);
        assertUntouched(lamp);
    }
}

void test_a_store_published_anew_in_the_middle()
{
    Lamp lamp;
    publish(lamp);
    lamp.cutAfter = 12000;
    lamp.replaceAt["firmware/2.1.0.bin"] = noise(20000, 9);
    TEST_ASSERT_TRUE(run(lamp).error == Error::Changed);
    assertUntouched(lamp);
}

void test_answers_that_are_not_the_file()
{
    Lamp none;
    TEST_ASSERT_TRUE(run(none).error == Error::NotFound);
    Lamp moved;
    publish(moved);
    moved.moved = "http://elsewhere.example/";
    TEST_ASSERT_TRUE(run(moved).error == Error::Redirected);
    Lamp page; // a portal that answers everything with its own page
    page.files["update-1.slu"] = bytes("<html>" + std::string(3000, 'x') + "\n</html>\n");
    TEST_ASSERT_TRUE(run(page).error == Error::BadSignature);
    Lamp tiny;
    tiny.files["update-1.slu"] = bytes("no");
    TEST_ASSERT_TRUE(run(tiny).error == Error::BadFile);
    assertUntouched(moved);
}

void test_another_lamps_file()
{
    Lamp lamp;
    Offer o;
    o.matrix = "32x16x1";
    publish(lamp, o);
    TEST_ASSERT_TRUE(run(lamp).error == Error::OtherLamp);
    o.matrix = "16x16x1";
    o.target = "2";
    publish(lamp, o);
    TEST_ASSERT_TRUE(run(lamp).error == Error::OtherLamp);
    assertUntouched(lamp);
}

void test_not_now_leaves_the_panel_alone()
{
    Lamp lamp;
    publish(lamp);
    lamp.s.now = kReleased;
    Run r = run(lamp);
    TEST_ASSERT_TRUE(r.outcome == Outcome::Decided && r.decision == Decision::Later);
    TEST_ASSERT_TRUE(r.due > kReleased && r.due < kReleased + kSpreadS + kDay + 5400);
    lamp.s.now = kReleased + 8 * kDay;
    lamp.used = true;
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::InUse);
    TEST_ASSERT_EQUAL_INT(0, lamp.lights);
    assertUntouched(lamp);
    lamp.s.asked = true; // the owner at the panel is the one who asked
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::Ready);
}

void test_somebody_comes_while_it_is_loading()
{
    // The image is there and good, and must be forgotten all the same.
    Lamp lamp;
    Offer o;
    o.abi = 2;
    publish(lamp, o);
    lamp.usedAfter = 0;
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::InUse);
    TEST_ASSERT_TRUE(lamp.writes > 20);
    assertUntouched(lamp);
    lamp.writes = 0;
    lamp.s.asked = true;
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::Ready);
}

void test_the_signature_waits_for_memory_but_not_forever()
{
    Lamp lamp;
    publish(lamp);
    lamp.noMemory = 50;
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::Ready);
    Lamp poor;
    publish(poor);
    poor.noMemory = 1000000;
    TEST_ASSERT_TRUE(run(poor).error == Error::NoMemory);
    assertUntouched(poor);
}

void test_no_room_for_the_connection_closes_the_panel_first()
{
    Lamp lamp;
    publish(lamp);
    lamp.noRoom = true;
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::Ready);
    TEST_ASSERT_EQUAL_INT(1, lamp.lights); // once, and it stays closed

    lamp.lightOn = false;
    lamp.lights = 0;
    lamp.s.now = kReleased; // nothing to do today: the panel comes back
    TEST_ASSERT_TRUE(run(lamp).decision == Decision::Later);
    TEST_ASSERT_EQUAL_INT(2, lamp.lights);
    assertUntouched(lamp);

    lamp.reachable = false; // what a connection without heap looks like from here
    TEST_ASSERT_TRUE(run(lamp).outcome == Outcome::Failed);
    assertUntouched(lamp);

    lamp.reachable = true;
    lamp.s.now = kReleased + 8 * kDay;
    lamp.noStage = true;
    TEST_ASSERT_TRUE(run(lamp).error == Error::Flash);
    assertUntouched(lamp);
}

void test_retries_get_rarer()
{
    uint32_t last = 0;
    for (int n = 1; n < 256; ++n)
    {
        const uint32_t h = retryHours(uint8_t(n));
        TEST_ASSERT_TRUE(h >= last && h >= 1 && h <= 24);
        last = h;
    }
    TEST_ASSERT_EQUAL_UINT32(24, last);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_versions_compare_as_numbers);
    RUN_TEST(test_the_day_is_the_lamps_own_and_does_not_move);
    RUN_TEST(test_decisions);
    RUN_TEST(test_installs_at_night);
    RUN_TEST(test_installs_only_after_hours_without_a_break);
    RUN_TEST(test_the_owner_puts_it_off_for_a_day_at_most);
    RUN_TEST(test_the_last_picture_is_left_standing);
    RUN_TEST(test_paths_stay_inside_the_store);
    RUN_TEST(test_the_update_file_is_read);
    RUN_TEST(test_a_line_missing_twice_or_wrong_spoils_the_file);
    RUN_TEST(test_a_module_does_not_pass_for_an_update_file);
    RUN_TEST(test_an_update_goes_through);
    RUN_TEST(test_a_new_abi_brings_the_installed_modules);
    RUN_TEST(test_whole_files_when_the_server_has_no_ranges_or_no_limit);
    RUN_TEST(test_a_cut_anywhere_is_resumed);
    RUN_TEST(test_the_internet_gone_anywhere_changes_nothing);
    RUN_TEST(test_a_flash_write_refused_anywhere_changes_nothing);
    RUN_TEST(test_what_is_not_the_stores_is_refused);
    RUN_TEST(test_a_store_published_anew_in_the_middle);
    RUN_TEST(test_answers_that_are_not_the_file);
    RUN_TEST(test_another_lamps_file);
    RUN_TEST(test_not_now_leaves_the_panel_alone);
    RUN_TEST(test_somebody_comes_while_it_is_loading);
    RUN_TEST(test_the_signature_waits_for_memory_but_not_forever);
    RUN_TEST(test_no_room_for_the_connection_closes_the_panel_first);
    RUN_TEST(test_retries_get_rarer);
    return UNITY_END();
}
