#ifdef LAMP_MODULES

#include "Store.h"

#include <Arduino.h>
#include <FastLED.h>
#include <user_interface.h>

#include <atomic>
#include <new>

#include "core/Registry.h"
#include "hal/Storage.h"
#include "net/Log.h"
#include "rollback/Rollback.h"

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
        // Long enough for the client to read that it worked.
        constexpr uint32_t kRestartMs = 700;

        // --- crash guard ---
        // Two crashes in a row with modules loaded, and the lamp starts once
        // without them: a module that hangs would otherwise restart it forever.
        // In RTC memory, which a reset keeps and power loss clears. Past the
        // first 128 bytes, which belong to the OTA command.
        constexpr uint32_t kGuardSlot = 32;
        constexpr uint32_t kGuardMagic = 0x4D4F4400;
        constexpr uint8_t kMaxCrashes = 2;
        constexpr uint32_t kStableMs = 300000; // a crash may take minutes to come round
        bool g_guardArmed = false;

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
        uint32_t exportCount() { return uint32_t(modules_exports_end - modules_exports); }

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
        bool present(uint32_t address, Header& h)
        {
            if (word(address) != kMagic) return false;
            h = readHeader(address);
            return h.loadAddress == address && h.size > kHeaderSize && h.size <= kMaxImage &&
                   address + h.size <= kTableAddress;
        }

        bool crashed()
        {
            const uint32_t reason = ESP.getResetInfoPtr()->reason;
            return reason == REASON_WDT_RST || reason == REASON_EXCEPTION_RST || reason == REASON_SOFT_WDT_RST;
        }

        // True if modules may be loaded on this boot.
        bool guard()
        {
            uint32_t v = 0;
            ESP.rtcUserMemoryRead(kGuardSlot, &v, sizeof(v));
            uint8_t crashes = (v & 0xFFFFFF00) == kGuardMagic ? uint8_t(v) : 0;
            crashes = crashed() ? uint8_t(crashes + 1) : 0;
            const bool safe = crashes < kMaxCrashes;
            v = kGuardMagic | (safe ? crashes : 0);
            ESP.rtcUserMemoryWrite(kGuardSlot, &v, sizeof(v));
            g_guardArmed = crashes > 0;
            return safe;
        }

        // --- an install in progress ---
        // The chunk buffer has one owner at a time, told by the step: the
        // server's callback fills it in Filling, tick() empties it in Ready.
        enum class Step : uint8_t { Idle, Waiting, Filling, Ready, Done };
        std::atomic<Step> g_step{Step::Idle};
        uint8_t* g_chunk = nullptr;
        size_t g_chunkLen = 0;
        uint32_t g_chunkAt = 0;
        std::atomic<uint32_t> g_next{0};
        std::atomic<const char*> g_error{nullptr};
        std::atomic<uint32_t> g_remove{0};
        uint32_t g_touchedMs = 0;
        uint32_t g_doneMs = 0;

        Header g_header;
        uint32_t g_target = 0; // address the module is being written to
        uint32_t g_crc = 0;

        void fail(const char* why)
        {
            g_error = why;
            g_step = Step::Idle;
            g_next = 0;
            delete[] g_chunk;
            g_chunk = nullptr;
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
                for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m))
                    if (m < top) start = m, end = m + sectorsUp(word(m + offsetof(Header, size)));
                if (top - end >= need) return top - need;
                if (start == firmwareEnd()) return 0;
                top = start;
            }
        }

        uint32_t find(uint32_t effectId, uint32_t except)
        {
            for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m))
                if (m != except && word(m + offsetof(Header, id)) == effectId) return m;
            return 0;
        }

        // Clearing the magic is enough: the sectors are erased when reused.
        bool erase(uint32_t address)
        {
            uint32_t zero = 0;
            return ESP.flashWrite(address - kFlashBase, &zero, 4) && word(address) == 0;
        }

        const char* start()
        {
            if (g_chunkLen < kHeaderSize) return PSTR("файл слишком короткий");
            memcpy(&g_header, g_chunk, kHeaderSize);
            switch (judge(g_header, exportCount(), EFFECT_ARENA_SIZE))
            {
            case Verdict::Ok: break;
            case Verdict::NotModule: return PSTR("это не модуль эффекта");
            case Verdict::WrongLamp: return PSTR("модуль для другой лампы");
            case Verdict::OtherAbi: return PSTR("модуль для другой версии прошивки");
            case Verdict::TooLarge: return PSTR("эффект слишком большой");
            case Verdict::Broken: return PSTR("файл повреждён");
            }
            g_target = place(g_header.size);
            if (g_target == 0) return PSTR("не хватает места");
            g_crc = kCrcStart;
            return nullptr;
        }

        const char* finish()
        {
            if (crcEnd(g_crc) != g_header.fileCrc) return PSTR("файл повреждён");
            const uint32_t at = g_target - kFlashBase;
            uint32_t own[2] = {g_target, imageCrc(g_target, g_header.size)};
            if (!ESP.flashWrite(at + offsetof(Header, loadAddress), own, sizeof(own))) return PSTR("ошибка записи");
            uint32_t magic = kMagic;
            if (!ESP.flashWrite(at, &magic, 4)) return PSTR("ошибка записи");
            Header h;
            if (!present(g_target, h) || h.imageCrc != own[1]) return PSTR("ошибка записи");
            // An older copy goes only now that the new one is complete.
            if (const uint32_t old = find(g_header.id, g_target)) erase(old);
            return nullptr;
        }

        const char* writeChunk()
        {
            if (g_chunkAt == 0)
                if (const char* e = start()) return e;
            const uint32_t n = g_chunkAt / kChunkFile;
            const uint32_t bytes = chunkBytes(g_header.size, n);
            if (g_chunkLen != bytes + kChunkMap) return PSTR("файл повреждён");
            for (size_t i = n == 0 ? kHeaderSize : 0; i < g_chunkLen; ++i) g_crc = crcByte(g_crc, g_chunk[i]);

            auto* words = reinterpret_cast<uint32_t*>(g_chunk);
            if (!relocate(words, bytes, g_chunk + bytes, g_target, g_header.size)) return PSTR("файл повреждён");
            if (n == 0) words[0] = kErased; // the magic comes last, in finish()

            const uint32_t to = g_target - kFlashBase + n * kChunkData;
            if (to % kSector == 0 && !ESP.flashEraseSector(to / kSector)) return PSTR("ошибка записи");
            if (!ESP.flashWrite(to, words, bytes)) return PSTR("ошибка записи");
            if (n + 1 < chunkCount(g_header.size))
            {
                g_next = g_chunkAt + kChunkFile;
                return nullptr;
            }
            return finish();
        }

        void restartSoon(uint32_t nowMs)
        {
            delete[] g_chunk;
            g_chunk = nullptr;
            g_doneMs = nowMs;
            g_step = Step::Done;
        }
    }

    uint32_t nextInstalled(uint32_t address)
    {
        Header h;
        if (address == 0) address = firmwareEnd();
        else address += sectorsUp(word(address + offsetof(Header, size)));
        for (; address < kTableAddress; address += kSector)
            if (present(address, h)) return address;
        return 0;
    }

    void begin()
    {
        if (!syncTable())
        {
            Serial.println(F("modules: the export table cannot be written"));
            return;
        }
        if (!guard())
        {
            Serial.println(F("modules: skipped after repeated crashes"));
            return;
        }
        for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m))
        {
            const Header h = readHeader(m);
            const char* state = PSTR("ok");
            if (judge(h, exportCount(), EFFECT_ARENA_SIZE) != Verdict::Ok) state = PSTR("other firmware");
            else if (imageCrc(m, h.size) != h.imageCrc) state = PSTR("damaged");
            else if (core::Registry::byId(h.id) != nullptr) state = PSTR("built in already");
            else core::Registry::add(*reinterpret_cast<const core::EffectDesc*>(m + h.descOffset));
            Serial.printf_P(PSTR("module: 0x%08x %u B id %08x %S\n"), unsigned(m), unsigned(h.size), unsigned(h.id), state);
        }
    }

    bool feed(uint32_t at, const uint8_t* data, size_t len, size_t index, size_t total)
    {
        if (index == 0)
        {
            const Step s = g_step;
            if (s == Step::Ready || s == Step::Done) return false;
            if (total == 0 || total > kChunkFile || at % kChunkFile != 0) return false;
            if (at != 0 && (s == Step::Idle || at != g_next)) return false;
            if (g_chunk == nullptr) g_chunk = new (std::nothrow) uint8_t[kChunkFile];
            if (g_chunk == nullptr) return false;
            if (at == 0) g_error = nullptr;
            g_chunkAt = at;
            g_chunkLen = 0;
            g_step = Step::Filling;
        }
        // Two clients at once: the pieces of the one that lost the buffer.
        if (g_step != Step::Filling || at != g_chunkAt || index != g_chunkLen || index + len > kChunkFile) return false;
        memcpy(g_chunk + index, data, len);
        g_chunkLen += len;
        g_touchedMs = millis();
        if (g_chunkLen == total) g_step = Step::Ready;
        return true;
    }

    void requestRemove(uint32_t effectId)
    {
        g_error = nullptr;
        g_remove = effectId;
    }

    void tick(uint32_t nowMs)
    {
        if (g_guardArmed && nowMs > kStableMs)
        {
            g_guardArmed = false;
            uint32_t v = kGuardMagic;
            ESP.rtcUserMemoryWrite(kGuardSlot, &v, sizeof(v));
        }

        switch (g_step.load())
        {
        case Step::Ready:
        {
            if (const char* e = writeChunk()) fail(e);
            else if (g_chunkAt / kChunkFile + 1 >= chunkCount(g_header.size)) restartSoon(nowMs);
            else g_step = Step::Waiting;
            return;
        }
        case Step::Waiting:
        case Step::Filling:
            if (millis() - g_touchedMs > kSessionMs) fail(PSTR("загрузка прервалась"));
            return;
        case Step::Done:
            if (nowMs - g_doneMs < kRestartMs) return;
            hal::storage().flush();
            rollback::beforeRestart();
            ESP.restart();
            return;
        case Step::Idle: break;
        }

        if (const uint32_t id = g_remove)
        {
            g_remove = 0;
            const uint32_t m = find(id, 0);
            if (m == 0) fail(PSTR("такого эффекта нет"));
            else if (!erase(m)) fail(PSTR("ошибка записи"));
            else restartSoon(nowMs);
        }
    }

    Usage usage()
    {
        Usage u{firmwareEnd() - kFlashBase, 0, 0};
        for (uint32_t m = nextInstalled(0); m != 0; m = nextInstalled(m))
            u.modules += sectorsUp(word(m + offsetof(Header, size)));
        u.free = kTableOffset - u.firmware - u.modules;
        return u;
    }

    uint32_t nextOffset() { return g_next; }
    bool done() { return g_step == Step::Done; }
    const char* error() { return g_error; }
}

#endif
