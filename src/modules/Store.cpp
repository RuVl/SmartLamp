#ifdef LAMP_MODULES

#include "Store.h"

#include <Arduino.h>
#include <FastLED.h>
#include <Updater.h>
#include <user_interface.h>

#include <atomic>
#include <new>

#include "Guard.h"
#include "Signature.h"
#include "app/Keys.h"
#include "core/Registry.h"
#include "hal/Storage.h"
#include "net/Config.h"
#include "net/Log.h"
#include "net/Net.h"

// What a module's random16() ends up calling (ModulePrefix.h).
extern "C" uint16_t module_random16() { return random16(); }

extern "C" const uint32_t modules_exports[];
extern "C" const uint32_t modules_exports_end[];

namespace modules
{
    namespace
    {
        constexpr uint32_t kFlashBase = 0x40200000; // where the first megabyte is mapped
        constexpr uint32_t kSector = 4096;
        // The export table, in the last sector of that megabyte. Modules have
        // this address built in (tools/module.py): it never moves.
        constexpr uint32_t kTableOffset = 0xFF000;
        constexpr uint32_t kTableAddress = kFlashBase + kTableOffset;

        // An install nobody continues is dropped, and its buffer with it.
        constexpr uint32_t kSessionMs = 10000;
        // A batch whose client has gone before the restart it was made for: the
        // lamp restarts by itself, or what was installed would stay out of the
        // catalogue until somebody pulls the plug. Longer than the store page
        // waits for a lamp it has lost in the middle (StorePage.html).
        constexpr uint32_t kBatchMs = 90000;
        // Long enough for the client to read that it worked.
        constexpr uint32_t kRestartMs = 700;
        // How long a signature waits for heap: a page being built passes.
        constexpr uint32_t kHeapWaitMs = 8000;

        // A removed module whose code may still be running, or whose name the
        // panel may still show: not installed any more, but its sectors are
        // not free until the next boot. kMagic with bits cleared, so it is
        // written over it.
        constexpr uint32_t kLeaving = kMagic & 0xFFFF;

        // GuardRecord's place in RTC memory (Guard.h), past the first 128 bytes,
        // which belong to the OTA command.
        constexpr uint32_t kGuardSlot = 32;
        constexpr uint32_t kCrashSlot = 35; // kCrashMark, if the last run ended so
        static_assert(kGuardSlot + sizeof(GuardRecord) / 4 == kCrashSlot, "side by side");
        constexpr uint32_t kStableMs = 300000; // a crash may take minutes to come round
        GuardRecord g_guard;
        bool g_guardArmed = false;
        bool g_skipped = false;

        // Modules whose checksum failed at boot, a bit per sector. Checked once:
        // it takes a millisecond or two each, and the list is polled.
        uint8_t g_broken[0x100000 / kSector / 8];

        uint32_t sectorsUp(uint32_t bytes) { return (bytes + kSector - 1) & ~(kSector - 1); }
        uint32_t word(uint32_t address) { return *reinterpret_cast<const volatile uint32_t*>(address); }

        Header readHeader(uint32_t address)
        {
            Header h;
            auto* out = reinterpret_cast<uint32_t*>(&h);
            for (size_t i = 0; i < kHeaderSize / 4; ++i) out[i] = word(address + i * 4);
            return h;
        }

        uint32_t flashWord(uint32_t i) { return word(uint32_t(&modules_exports[i])); }

        uint32_t firmwareEnd()
        {
            // getSketchSize() walks the image's segments; once is enough.
            static uint32_t end = 0;
            if (end == 0) end = kFlashBase + sectorsUp(ESP.getSketchSize());
            return end;
        }

        // Copies the export table to its fixed sector if this firmware's
        // differs - that is, on the first boot after an update. Power lost half
        // way leaves a table that differs again.
        bool syncTable()
        {
            const uint32_t n = exportCount();
            bool same = word(kTableAddress) == kTableMagic;
            for (uint32_t i = 0; same && i < n; ++i)
                same = word(kTableAddress + 4 + i * 4) == flashWord(i);
            if (same) return true;
            if (!ESP.flashEraseSector(kTableOffset / kSector)) return false;
            uint32_t block[32];
            for (uint32_t i = 0; i < n; i += 32)
            {
                const uint32_t part = n - i < 32 ? n - i : 32;
                for (uint32_t k = 0; k < part; ++k) block[k] = flashWord(i + k);
                if (!ESP.flashWrite(kTableOffset + 4 + i * 4, block, part * 4)) return false;
            }
            uint32_t magic = kTableMagic;
            if (!ESP.flashWrite(kTableOffset, &magic, 4)) return false;
            for (uint32_t i = 0; i < n; ++i)
                if (word(kTableAddress + 4 + i * 4) != flashWord(i)) return false;
            return true;
        }

        uint32_t imageCrc(uint32_t address, uint32_t size)
        {
            uint32_t crc = kCrcStart;
            for (uint32_t i = kHeaderSize; i < size; i += 4) crc = crcWord(crc, word(address + i));
            return crcEnd(crc);
        }

        // Is there a module here that belongs here? Whether this firmware can
        // run it is another question.
        bool present(uint32_t address, Header& h, bool leaving)
        {
            const uint32_t magic = word(address);
            if (magic != kMagic && !(leaving && magic == kLeaving)) return false;
            h = readHeader(address);
            return h.loadAddress == address && h.size > kHeaderSize && h.size <= kMaxImage &&
                   address + h.size <= kTableAddress;
        }

        uint32_t next(uint32_t address, bool leaving)
        {
            Header h;
            if (address == 0) address = firmwareEnd();
            else address += sectorsUp(word(address + offsetof(Header, size)));
            for (; address < kTableAddress; address += kSector)
                if (present(address, h, leaving)) return address;
            return 0;
        }

        uint32_t find(uint32_t effectId, uint32_t except = 0)
        {
            for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m))
                if (m != except && word(m + offsetof(Header, id)) == effectId) return m;
            return 0;
        }

        // Clears bits of one word, which flash can do without an erase.
        bool overwrite(uint32_t address, uint32_t value)
        {
            return ESP.flashWrite(address - kFlashBase, &value, 4) && word(address) == value;
        }

        // Turns a module on or off (Format.h, switchedOff).
        bool setOff(uint32_t address, bool off)
        {
            const uint32_t at = address + offsetof(Header, toggles);
            const uint32_t now = word(at);
            if (switchedOff(now) == off) return true;
            return now != 0 && overwrite(at, toggled(now));
        }

        uint8_t brokenBit(uint32_t address) { return uint8_t(1 << ((address / kSector) & 7)); }
        uint8_t& brokenByte(uint32_t address) { return g_broken[(address - kFlashBase) / kSector / 8]; }

        bool crashed()
        {
            uint32_t mark = 0, none = 0;
            ESP.rtcUserMemoryRead(kCrashSlot, &mark, sizeof(mark));
            ESP.rtcUserMemoryWrite(kCrashSlot, &none, sizeof(none));
            return endedInCrash(ESP.getResetInfoPtr()->reason, mark);
        }

        bool whole(uint32_t address) { return (brokenByte(address) & brokenBit(address)) == 0; }

        // Before anything asks for a module by its effect: that finds one copy.
        void dropDoubles()
        {
            for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m))
                while (const uint32_t other = find(word(m + offsetof(Header, id)), m))
                {
                    const bool keep = betterCopy(readHeader(m), whole(m), readHeader(other), whole(other));
                    if (!overwrite(keep ? other : m, 0) || !keep) break;
                }
        }

        void saveGuard() { ESP.rtcUserMemoryWrite(kGuardSlot, reinterpret_cast<uint32_t*>(&g_guard), sizeof(g_guard)); }

        // The image's CRC, which elf2bin.py writes into every firmware.
        uint32_t build() { return word(kFlashBase + 0x1014); }

        // True if modules may be loaded on this boot.
        bool guard()
        {
            ESP.rtcUserMemoryRead(kGuardSlot, reinterpret_cast<uint32_t*>(&g_guard), sizeof(g_guard));
            const GuardAction a = guardBoot(g_guard, build(), crashed(), [](uint32_t id) { return find(id) != 0; });
            saveGuard();
            g_guardArmed = (g_guard.tag & 0xFF) != 0;
            if (a.kind == GuardAction::SwitchOff)
            {
                Serial.printf_P(PSTR("module: id %08x switched off after two crashes\n"), unsigned(a.effect));
                return setOff(find(a.effect), true);
            }
            return a.kind == GuardAction::LoadAll;
        }

        // --- an install in progress ---
        struct Session
        {
            uint8_t piece[kChunkFile]; // first, for its alignment: relocated in place as words
            Header header;
            FileHash hash;             // of the file as it came
            uint8_t digest[kHashSize];
            uint32_t target;           // address the module is being written to
            uint32_t crc;
            uint32_t verifyMs = 0;
        };

        // The piece buffer has one owner at a time, told by the step: the
        // server's callback fills it in Filling, tick() empties it in Ready.
        enum class Step : uint8_t { Idle, Waiting, Filling, Ready, Done };
        std::atomic<Step> g_step{Step::Idle};
        Session* g_session = nullptr;
        size_t g_len = 0;
        uint32_t g_at = 0;
        bool g_more = false;
        std::atomic<uint32_t> g_next{0};
        std::atomic<const char*> g_error{nullptr};
        uint32_t g_touchedMs = 0;
        uint32_t g_doneMs = 0;
        // The list of modules is not the one this start began with. Only a restart clears it.
        std::atomic<bool> g_changed{false};

        // The one request waiting for tick().
        enum class Request : uint8_t { None, Remove, Enable, Restart };
        std::atomic<Request> g_request{Request::None};
        uint32_t g_requestId = 0;
        bool g_requestMore = false;

        // Developer mode was switched. Settings reach flash ten seconds later,
        // and "off" is not one to lose to a power cut.
        std::atomic<bool> g_saveNow{false};

        void endSession()
        {
            delete g_session;
            g_session = nullptr;
            g_next = 0;
        }

        void fail(const char* why)
        {
            g_error = why; // before the offset: a client looks at both
            endSession();
            g_step = Step::Idle;
            net::logError(String(F("Модуль: ")) + reinterpret_cast<const __FlashStringHelper*>(why));
        }

        // The highest gap that fits, below the table.
        uint32_t place(uint32_t size)
        {
            const uint32_t need = sectorsUp(size);
            uint32_t top = kTableAddress;
            while (true)
            {
                // The module closest below `top`.
                uint32_t start = firmwareEnd(), end = firmwareEnd();
                for (uint32_t m = next(0, true); m != 0; m = next(m, true))
                    if (m < top) start = m, end = m + sectorsUp(word(m + offsetof(Header, size)));
                if (top - end >= need) return top - need;
                if (start == firmwareEnd()) return 0;
                top = start;
            }
        }

        core::Flash nameOf(uint32_t address, const Header& h)
        {
            if (whole(address) && h.descOffset % 4 == 0 && h.descOffset <= h.size - 20)
            {
                const uint32_t name = word(address + h.descOffset); // EffectDesc::name
                if (name >= address && name < address + h.size)
                {
                    const core::Flash text(reinterpret_cast<const char*>(name));
                    if (core::fnv1a(text) == h.id) return text;
                }
            }
            return FSTR("?");
        }

        // The effect's saved parameters. Which they are only the effect knows:
        // it is built once more, aside, and asked.
        void eraseSettings(uint32_t address, const Header& h)
        {
            auto* arena = new (std::nothrow) uint64_t[(h.arena + 7) / 8];
            if (arena == nullptr) return;
            const auto* desc = reinterpret_cast<const core::EffectDesc*>(address + h.descOffset);
            core::Effect* effect = core::flashRead(desc->construct)(arena);
            for (core::Param* p = effect->params(); p != nullptr; p = p->next())
                if (p->persisted()) hal::storage().remove(hal::paramKey(h.id, p->key()));
            effect->~Effect();
            delete[] arena;
        }

        const char* remove(uint32_t effectId)
        {
            const uint32_t m = find(effectId);
            if (m == 0) return PSTR("такого эффекта нет");
            const Header h = readHeader(m);
            const State state = describe(m).state;
            // Out of the list first, its code still in flash: a module that
            // crashes the lamp even now is then gone all the same.
            if (!overwrite(m, kLeaving)) return PSTR("ошибка записи");
            g_changed = true;
            // Not a built-in effect's: that one goes on using the same keys.
            // Nor another ABI's: this firmware cannot build it.
            if (state == State::Ok || state == State::Off) eraseSettings(m, h);
            return nullptr;
        }

        // Effects after the next boot, at most: the built-in and the installed.
        uint16_t catalogueSize()
        {
            uint16_t n = 0;
            for (const core::EffectInfo* e = core::Registry::head(); e != nullptr; e = e->next())
                if (builtIn(*e)) ++n;
            for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m)) ++n;
            return n;
        }

        const char* start(Session& s)
        {
            if (g_len < kHeaderSize) return PSTR("файл слишком короткий");
            memcpy(&s.header, s.piece, kHeaderSize);
            switch (judge(s.header, exportCount(), EFFECT_ARENA_SIZE))
            {
            case Verdict::Ok: break;
            case Verdict::NotModule: return PSTR("это не модуль эффекта");
            case Verdict::WrongLamp: return PSTR("модуль для другой лампы");
            case Verdict::OtherAbi: return PSTR("модуль для другой версии прошивки");
            case Verdict::TooLarge: return PSTR("эффект слишком большой");
            case Verdict::Broken: return PSTR("файл повреждён");
            }
            const core::EffectInfo* same = core::Registry::byId(s.header.id);
            if (same != nullptr && builtIn(*same)) return PSTR("этот эффект уже есть в прошивке");
            // Signed once is signed forever: whoever stands between the lamp and
            // the store could hand out an old version with a known fault. One
            // that does not work here may be replaced by anything.
            const uint32_t installed = find(s.header.id);
            if (installed != 0 && !developer() && s.header.version < word(installed + offsetof(Header, version)))
            {
                const State state = describe(installed).state;
                if (state == State::Ok || state == State::Off) return PSTR("на лампе уже более новая версия эффекта");
            }
            // The registry's table is fixed. What does not fit into it would be
            // installed, take its flash and never be offered.
            if (installed == 0 && catalogueSize() >= core::kEffectCapacity)
                return PSTR("слишком много эффектов, удалите лишние");
            s.target = place(s.header.size);
            if (s.target == 0) return PSTR("не хватает места");
            s.crc = kCrcStart;
            return nullptr;
        }

        const char* writeChunk(Session& s)
        {
            if (g_at == 0)
                if (const char* e = start(s)) return e;
            const uint32_t n = g_at / kChunkFile;
            const uint32_t bytes = chunkBytes(s.header.size, n);
            if (g_len != bytes + kChunkMap) return PSTR("файл повреждён");
            s.hash.add(s.piece, g_len);
            for (size_t i = n == 0 ? kHeaderSize : 0; i < g_len; ++i) s.crc = crcByte(s.crc, s.piece[i]);

            auto* words = reinterpret_cast<uint32_t*>(s.piece);
            if (!relocate(words, bytes, s.piece + bytes, s.target, s.header.size)) return PSTR("файл повреждён");
            if (n == 0)
            {
                words[0] = kErased; // the magic comes last, in finish()
                // The lamp's own words, whatever the file says.
                words[offsetof(Header, loadAddress) / 4] = kErased;
                words[offsetof(Header, imageCrc) / 4] = kErased;
                words[offsetof(Header, toggles) / 4] = kErased;
            }

            const uint32_t to = s.target - kFlashBase + n * kChunkData;
            if (to % kSector == 0 && !ESP.flashEraseSector(to / kSector)) return PSTR("ошибка записи");
            if (!ESP.flashWrite(to, words, bytes)) return PSTR("ошибка записи");
            // What was signed is what the CPU will run: a chip that wears out
            // does not report a bit that failed to change.
            for (uint32_t i = 0; i < bytes / 4; ++i)
                if (word(kFlashBase + to + i * 4) != words[i]) return PSTR("ошибка записи");
            return nullptr;
        }

        const char* finish(Session& s)
        {
            const uint32_t at = s.target - kFlashBase;
            uint32_t own[2] = {s.target, imageCrc(s.target, s.header.size)};
            if (!ESP.flashWrite(at + offsetof(Header, loadAddress), own, sizeof(own))) return PSTR("ошибка записи");
            if (!overwrite(s.target, kMagic)) return PSTR("ошибка записи");
            g_changed = true;
            Header h;
            if (!present(s.target, h, false) || h.imageCrc != own[1]) return PSTR("ошибка записи");
            brokenByte(s.target) &= uint8_t(~brokenBit(s.target));
            // An older copy goes only now that the new one is complete.
            if (const uint32_t old = find(s.header.id, s.target)) overwrite(old, kLeaving);
            String line(F("Модуль «"));
            line += net::fs(nameOf(s.target, h));
            line += F("» установлен");
            if (s.verifyMs != 0) line = line + F(", подпись проверена за ") + s.verifyMs + F(" мс");
            net::logInfo(line);
            return nullptr;
        }

        void restartSoon()
        {
            endSession();
            // Not the tick's own time: that was taken before the signature
            // check, which may be longer than the whole wait.
            g_doneMs = millis();
            g_step = Step::Done;
        }

        void takePiece()
        {
            Session& s = *g_session;
            if (g_at == 0 || g_at < trailerAt(s.header.size))
            {
                if (const char* e = writeChunk(s)) return fail(e);
                g_next = g_at + g_len;
                g_step = Step::Waiting;
                return;
            }

            if (g_len != kTrailer || crcEnd(s.crc) != s.header.fileCrc) return fail(PSTR("файл повреждён"));
            if (!developer())
            {
                s.hash.finish(s.digest);
                const uint32_t startMs = millis();
                switch (checkSignature(s.digest, s.piece))
                {
                case Signature::Good: s.verifyMs = millis() - startMs; break;
                case Signature::Missing: return fail(PSTR("эффект без подписи магазина"));
                case Signature::Bad: return fail(PSTR("подпись не от магазина, или файл изменён"));
                case Signature::NoMemory:
                    if (startMs - g_touchedMs > kHeapWaitMs) fail(PSTR("лампе не хватило памяти, попробуйте ещё раз"));
                    return; // the step stays: again on the next tick
                }
            }
            if (const char* e = finish(s)) return fail(e);
            if (!g_more) return restartSoon();
            endSession();
            g_step = Step::Idle;
        }

        void carryOut(Request request)
        {
            switch (request)
            {
            case Request::Remove:
                if (const char* e = remove(g_requestId)) return fail(e);
                if (g_requestMore) return;
                break;
            case Request::Enable:
            {
                const uint32_t m = find(g_requestId);
                if (m == 0) return fail(PSTR("такого эффекта нет"));
                if (!setOff(m, false)) return fail(PSTR("не получилось включить, установите эффект заново"));
                g_changed = true;
                break;
            }
            case Request::Restart: break;
            case Request::None: return;
            }
            restartSoon();
        }

        bool ask(Request request, uint32_t id, bool more)
        {
            if (g_step != Step::Idle || g_request != Request::None) return false;
            g_error = nullptr;
            g_requestId = id;
            g_requestMore = more;
            g_request = request;
            return true;
        }
    }

    uint32_t nextInstalled(uint32_t address) { return next(address, false); }

    uint32_t exportCount() { return uint32_t(modules_exports_end - modules_exports); }

    bool builtIn(const core::EffectInfo& effect) { return uint32_t(&effect.desc()) < firmwareEnd(); }

    bool developer() { return hal::storage().getInt(app::keys::kDeveloper, 0) != 0; }
    void setDeveloper(bool on)
    {
        hal::storage().setInt(app::keys::kDeveloper, on ? 1 : 0);
        g_saveNow = true;
    }

    Installed describe(uint32_t address)
    {
        const Header h = readHeader(address);
        State state = State::Ok;
        const core::EffectInfo* known = core::Registry::byId(h.id);
        const Verdict v = judge(h, exportCount(), EFFECT_ARENA_SIZE);
        if (v == Verdict::Broken || !whole(address)) state = State::Broken;
        else if (v != Verdict::Ok) state = State::Abi;
        else if (known != nullptr && builtIn(*known)) state = State::Builtin;
        else if (switchedOff(h.toggles)) state = State::Off;
        return {h.id, fileSize(h.size), sectorsUp(h.size), h.version, state, nameOf(address, h)};
    }

    void begin()
    {
        // Removed before the restart: nothing uses them now.
        for (uint32_t m = next(0, true); m != 0; m = next(m, true))
            if (word(m) == kLeaving) overwrite(m, 0);
        for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m))
            if (imageCrc(m, readHeader(m).size) != readHeader(m).imageCrc) brokenByte(m) |= brokenBit(m);
        dropDoubles();

        const bool load = guard(); // counts the crash whatever happens next
        if (!syncTable())
        {
            Serial.println(F("modules: the export table cannot be written"));
            return;
        }
        for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m))
        {
            const Header h = readHeader(m);
            const State state = describe(m).state;
            if (load && state == State::Ok)
                core::Registry::add(*reinterpret_cast<const core::EffectDesc*>(m + h.descOffset));
            Serial.printf_P(PSTR("module: 0x%08x %u B id %08x state %u\n"), unsigned(m), unsigned(h.size),
                            unsigned(h.id), unsigned(state));
        }
        g_skipped = !load;
        if (g_skipped) Serial.println(F("modules: not loaded this time, after repeated crashes"));
    }

    void effectStarting(uint32_t effectId)
    {
        guardActive(g_guard, effectId);
        saveGuard();
    }

    void restarting()
    {
        guardClosed(g_guard);
        saveGuard();
    }

    bool feed(uint32_t at, bool more, const uint8_t* data, size_t len, size_t index, size_t total)
    {
        if (index == 0)
        {
            const Step s = g_step;
            if (s == Step::Ready || s == Step::Done || g_request != Request::None) return false;
            if (total == 0 || total > kChunkFile) return false;
            if (at != 0 && (s == Step::Idle || at != g_next)) return false;
            if (at == 0)
            {
                endSession();
                g_error = nullptr;
                g_session = new (std::nothrow) Session;
            }
            if (g_session == nullptr) return false;
            g_at = at;
            g_len = 0;
            g_more = more;
            g_step = Step::Filling;
        }
        // Two clients at once: the pieces of the one that lost the buffer.
        if (g_step != Step::Filling || at != g_at || index != g_len || index + len > kChunkFile) return false;
        memcpy(g_session->piece + index, data, len);
        g_len += len;
        g_touchedMs = millis();
        if (g_len == total) g_step = Step::Ready;
        return true;
    }

    bool requestRemove(uint32_t effectId, bool more) { return ask(Request::Remove, effectId, more); }
    bool requestEnable(uint32_t effectId) { return ask(Request::Enable, effectId, false); }
    bool requestRestart() { return ask(Request::Restart, 0, false); }

    void tick(uint32_t nowMs)
    {
        if (g_guardArmed && nowMs > kStableMs)
        {
            g_guardArmed = false;
            guardStable(g_guard);
            saveGuard();
        }

        if (g_saveNow)
        {
            g_saveNow = false;
            hal::storage().flush();
        }

        switch (g_step.load())
        {
        case Step::Ready: takePiece(); return;
        case Step::Waiting:
        case Step::Filling:
            if (millis() - g_touchedMs > kSessionMs) fail(PSTR("загрузка прервалась"));
            return;
        case Step::Done:
            if (nowMs - g_doneMs < kRestartMs) return;
            hal::storage().flush();
            net::restart();
        case Step::Idle: break;
        }

        const Request request = g_request;
        if (request == Request::None)
        {
            if (g_changed && millis() - g_touchedMs > kBatchMs && !Update.isRunning()) restartSoon();
            return;
        }
        carryOut(request);
        g_touchedMs = millis();
        g_request = Request::None;
    }

    Usage usage()
    {
        Usage u{firmwareEnd() - kFlashBase, 0, 0};
        for (uint32_t m = next(0, true); m != 0; m = next(m, true))
            u.modules += sectorsUp(word(m + offsetof(Header, size)));
        u.free = kTableOffset - u.firmware - u.modules;
        return u;
    }

    uint32_t nextOffset() { return g_next; }
    bool done() { return g_step == Step::Done; }
    bool pending() { return g_changed; }
    const char* error() { return g_error; }
    bool skipped() { return g_skipped; }
}

// The core's hook, on its way to the restart after any crash it sees. A restart
// that was asked for does not pass here. One store: whatever has just failed,
// heap, flash or stack, must not be able to fail again.
extern "C" void custom_crash_callback(rst_info*, uint32_t, uint32_t)
{
    RTC_USER_MEM[modules::kCrashSlot] = modules::kCrashMark;
}

#endif
