#ifdef LAMP_MODULES

// A switch becomes a table in .rodata, which is heap on this chip: 180 bytes
// for the ones here.
#pragma GCC optimize("no-jump-tables", "no-tree-switch-conversion")

#include "SelfUpdate.h"

#include <Schedule.h>
#include <eboot_command.h>
#include <flash_hal.h>
#include <time.h>

#include <memory>
#include <new>

#include "Config.h"
#include "Log.h"
#include "Mqtt.h"
#include "SelfUpdateFlow.h"
#include "SelfUpdatePicture.h"
#include "SelfUpdateWire.h"
#include "StoreUrl.h"
#include "WebUi.h"
#include "Wifi.h"
#include "app/Lamp.h"
#include "core/Env.h"
#include "hal/Database.h"
#include "hal/Storage.h"
#include "modules/Signature.h"
#include "modules/Store.h"
#ifdef LAMP_ROLLBACK
#include "rollback/Rollback.h"
#endif

namespace net::update
{
    namespace
    {
        // --- where the store is --------------------------------------------------

        struct Address
        {
            char host[64];
            char base[64]; // "/SmartLamp/"
            uint16_t port;
        };

        bool readAddress(Address& a)
        {
            const String url(F(STORE_URL));
            const int from = kSecure ? 8 : 7;
            if (!kSecure && !url.startsWith(F("http://"))) return false;
            const int slash = url.indexOf('/', from);
            if (slash < 0) return false;
            String host = url.substring(from, slash);
            String base = url.substring(slash);
            if (!base.endsWith(F("/"))) base += '/';
            a.port = kSecure ? 443 : 80;
            const int colon = host.indexOf(':');
            if (colon >= 0)
            {
                a.port = uint16_t(host.substring(colon + 1).toInt());
                host.remove(colon);
            }
            if (host.isEmpty() || host.length() >= sizeof(a.host) || base.length() >= sizeof(a.base)) return false;
            strcpy(a.host, host.c_str());
            strcpy(a.base, base.c_str());
            return true;
        }

        // --- the staging area ------------------------------------------------------
        //
        // The firmware goes where Update puts any image, at the top of the free
        // two megabytes, 0x100000-0x300000. Module files go to the bottom of the
        // second one. The first belongs to the copy of the running firmware that
        // the rollback keeps.

        constexpr uint32_t kSector = 4096;
        constexpr uint32_t kStage = 0x200000;
        constexpr uint32_t kStageFiles = kStage + 2 * kSector;
        constexpr uint32_t kStageMagic = 0x55444C53; // "SLDU"
        constexpr uint32_t kErased = 0xFFFFFFFF;

        // Read by the firmware that was fetched with it: the two may be of
        // different versions, so this layout is as fixed as a file format.
        struct StageHead
        {
            uint32_t magic;    // last, when every file is there and checked
            uint32_t version;  // the firmware these are for
            uint32_t count;
            uint32_t tries[5]; // zeroed one by one, an attempt to install them each
        };
        struct StageFile
        {
            uint32_t at; // address in flash
            ModuleFile file;
        };
        static_assert(sizeof(StageHead) == 32 && sizeof(StageFile) % 4 == 0, "whole words: flash");
        constexpr uint8_t kStageTries = 3;
        constexpr uint32_t kStageMax = (2 * kSector - sizeof(StageHead)) / sizeof(StageFile);

        uint32_t sectorsUp(uint32_t bytes) { return (bytes + kSector - 1) & ~(kSector - 1); }

        template <typename T>
        bool readFlash(uint32_t at, T& to)
        {
            return ESP.flashRead(at, reinterpret_cast<uint32_t*>(&to), sizeof(T));
        }
        template <typename T>
        bool writeFlash(uint32_t at, const T& from)
        {
            return ESP.flashWrite(at, reinterpret_cast<const uint32_t*>(&from), sizeof(T));
        }

        uint32_t stageFileAt(uint32_t i) { return kStage + sizeof(StageHead) + i * sizeof(StageFile); }

        void forgetStage()
        {
            uint32_t magic = 0;
            readFlash(kStage, magic);
            if (magic != kStageMagic) return;
            magic = 0; // no erase needed, and nothing to wear out
            writeFlash(kStage, magic);
        }

        // --- this lamp ---------------------------------------------------------------

#ifdef LAMP_RELEASE
        constexpr bool kOwnBuild = false;
#else
        constexpr bool kOwnBuild = true;
#endif

        constexpr Version kRunning = parseVersion(LAMP_VERSION);
        static_assert(kRunning != 0, "[lamp] version is N.N.N");

        String versionText(Version v)
        {
            String s(v >> 24);
            s += '.';
            s += (v >> 12) & 0xFFF;
            s += '.';
            s += v & 0xFFF;
            return s;
        }

        uint32_t unixTime() { return core::env().clock.valid ? uint32_t(time(nullptr)) : 0; }

        uint32_t stored(size_t key) { return uint32_t(hal::database().get(key).toInt()); }
        void store(size_t key, uint32_t value) { hal::database().set(key, value); }

        constexpr uint32_t kQuietMs = 10 * 60 * 1000;
        Patience g_patience;
        bool g_inUse = false; // and it is worth waiting for

        bool g_light = false;
        volatile bool g_asked = false; // by a callback, until tick() sees it
        uint32_t g_askedMs = 0;            // then here, until the check starts

        // --- the board behind the flow -------------------------------------------

        class LampBoard final : public Board
        {
        public:
            bool asked = false;

            bool ready() { return readAddress(address_); }
            [[nodiscard]] int tlsError() const { return wire_.tlsError(); }
            [[nodiscard]] bool outOfMemory() const { return wire_.outOfMemory(); }

            bool open() override { return wire_.open(address_.host, address_.port); }
            bool isOpen() override { return wire_.isOpen(); }
            size_t read(uint8_t* to, size_t max) override { return wire_.read(to, max); }
            void close() override { wire_.close(); }
            uint32_t pieceMax() override { return kSecure ? kTlsPiece : 0; }

            bool ask(const char* path, uint32_t from, uint32_t to) override
            {
                // One write: in several, each would wait for the answer to the
                // one before it, which made the download three times as long.
                char request[400]; // fits kOut in SelfUpdateWire.cpp
                int n = snprintf_P(request, sizeof(request),
                                   PSTR("GET %s%s HTTP/1.1\r\nHost: %s\r\nUser-Agent: SmartLamp\r\nRange: bytes=%u-"),
                                   address_.base, path, address_.host, unsigned(from));
                if (n > 0 && to != 0) n += snprintf_P(request + n, sizeof(request) - n, PSTR("%u"), unsigned(to - 1));
                if (n <= 0 || size_t(n) + 5 > sizeof(request)) return false;
                strcpy_P(request + n, PSTR("\r\n\r\n"));
                return wire_.send(request, size_t(n) + 4);
            }

            void hashStart() override { hash_ = ::modules::FileHash(); }
            void hashAdd(const uint8_t* data, size_t len) override { hash_.add(data, len); }
            void hashEnd(uint8_t (&out)[32]) override { hash_.finish(out); }

            Error verify(const uint8_t (&hash)[32], const uint8_t* signature) override
            {
                switch (::modules::checkSignature(hash, signature))
                {
                case ::modules::Signature::Good: return Error::None;
                case ::modules::Signature::NoMemory: return Error::NoMemory;
                default: return Error::BadSignature;
                }
            }

            void consider(const Release& r, const ModuleFile& m) override
            {
                if (bad_) return;
                for (uint32_t a = ::modules::nextInstalled(0); a != 0; a = ::modules::nextInstalled(a))
                {
                    if (::modules::describe(a).id != m.id) continue;
                    // Under the new firmware's feet it will be overwritten; made
                    // for another interface it will not run.
                    const bool stays = r.abi == ::modules::kAbi && a - kMapped >= sectorsUp(r.size);
                    if (!stays) note(r, m);
                    return;
                }
            }

            uint8_t modules() override { return bad_ ? 0 : count_; }

            bool module(uint8_t i, ModuleFile& m) override
            {
                StageFile f;
                if (!readFlash(stageFileAt(i), f)) return false;
                m = f.file;
                return true;
            }

            bool stageModule(uint8_t i, uint32_t) override
            {
                StageFile f;
                if (!readFlash(stageFileAt(i), f)) return false;
                writeAt_ = f.at;
                held_ = 0;
                firmware_ = false;
                left_ = f.file.size;
                return true;
            }

            bool stageFirmware(uint32_t size) override
            {
                if (bad_ || Update.isRunning()) return false;
                eboot_command_clear(); // see arm(): it would point at what is overwritten now
                firmware_ = true;
                imageAt_ = FS_PHYS_ADDR - sectorsUp(size);
                got_ = 0;
                Update.runAsync(true); // no yield() of its own inside a write
                // Update takes 4 KB for its buffer when it sees 8 KB free, and
                // 256 bytes otherwise. The 4 KB are TLS's, so it is shown less.
                void* hidden[4] = {};
                for (void*& h : hidden)
                {
                    const uint32_t free = ESP.getFreeHeap(), block = ESP.getMaxFreeBlockSize();
                    if (free > kUpdateSees) h = malloc(min(free - kUpdateSees, block));
                }
                ours_ = Update.begin(size, U_FLASH);
                for (void* h : hidden) ::free(h);
                return ours_;
            }

            bool write(const uint8_t* data, size_t len) override
            {
                if (firmware_)
                {
                    // The first piece may be a single byte: what came along with
                    // the head of the answer.
                    if (got_ <= 2 && got_ + len > 2) flashMode_ = data[2 - got_];
                    got_ += uint32_t(len);
                    return Update.write(const_cast<uint8_t*>(data), len) == len;
                }
                // Flash takes whole words, the network brings what it likes.
                while (len > 0)
                {
                    const size_t part = min(len, sizeof(hold_) - held_);
                    memcpy(reinterpret_cast<uint8_t*>(hold_) + held_, data, part);
                    held_ += part;
                    data += part;
                    len -= part;
                    left_ -= part;
                    if (held_ < sizeof(hold_) && left_ > 0) continue;
                    if (writeAt_ % kSector == 0 && !ESP.flashEraseSector(writeAt_ / kSector)) return false;
                    if (!ESP.flashWrite(writeAt_, hold_, (held_ + 3) & ~size_t(3))) return false;
                    writeAt_ += sizeof(hold_);
                    held_ = 0;
                }
                return true;
            }

            bool readFirmware(uint32_t at, uint8_t* to, size_t len) override
            {
                if (!ESP.flashRead(imageAt_ + at, to, len)) return false;
                // Update puts this lamp's own flash mode into the header, the
                // way esptool does; the signature is over the byte as published.
                if (at == 0) to[2] = flashMode_;
                return true;
            }

            // Tells the boot loader to copy the image. The command sits in RTC
            // memory and any soft restart obeys it, a crash included, so it is
            // given right before the restart that is meant, and drop() takes it
            // back: left behind, it would sooner or later copy an image that is
            // being overwritten by the next download, and only USB helps then.
            bool arm(const Release& r)
            {
                if (count_ > 0)
                {
                    StageHead h;
                    memset(&h, 0xFF, sizeof(h));
                    h.version = r.version;
                    h.count = count_;
                    const uint32_t magic = kStageMagic;
                    if (!writeFlash(kStage, h) || !writeFlash(kStage, magic)) return false;
                }
                return Update.end();
            }

            void drop() override
            {
                if (ours_)
                {
                    // The only way to have Update forget an image. If all of it had
                    // arrived this gives the command, good image or not.
                    if (Update.isRunning()) Update.end();
                    eboot_command_clear();
                }
                ours_ = false;
                count_ = 0;
                bad_ = false;
                forgetStage();
            }

            void light(bool on) override
            {
                if (g_light == on) return;
                g_light = on;
                if (on)
                {
                    web::suspend();
                    mqtt::suspend();
                }
                else web::resume(); // MQTT dials again by itself, net::tick()
            }

            bool tight() override
            {
                return kSecure && (ESP.getFreeHeap() < Wire::heapNeeded() + kPanelMargin ||
                                           ESP.getMaxFreeBlockSize() < Wire::heapNeeded() / 2 + kPanelMargin);
            }

            void situation(Situation& s) override
            {
                s.running = kOwnBuild ? 0 : kRunning; // whatever the store has is news to an own build
                s.lampId = ESP.getChipId();
                const core::Clock& c = core::env().clock;
                s.now = unixTime();
                s.ofDay = c.hour * 3600u + c.minute * 60u + c.second;
                s.newestIssued = stored(kUpdateIssued);
                s.failed = stored(kUpdateFailed);
                s.asked = asked;
                s.automatic = hal::database().get(kUpdateAuto).toBool();
            }

            bool inUse() override { return g_inUse; }

            // At the panel, or with a finger on the lamp. Not every change of
            // state: home automation and the partner's lamp make those too.
            static bool owner()
            {
                const uint32_t now = millis(), panel = web::usedMs(), finger = app::lamp().handledMs();
                return (panel != 0 && now - panel < kQuietMs) || (finger != 0 && now - finger < kQuietMs);
            }

        private:
            static constexpr uint32_t kMapped = 0x40200000;
            static constexpr uint32_t kUpdateSees = 6000;
            static constexpr uint32_t kPanelMargin = 3000; // somebody may open it meanwhile

            void note(const Release& r, const ModuleFile& m)
            {
                bad_ = true;
                if (count_ == kStageMax) return;
                if (count_ == 0)
                {
                    eboot_command_clear(); // an upload's image may lie here
                    if (!ESP.flashEraseSector(kStage / kSector) || !ESP.flashEraseSector(kStage / kSector + 1)) return;
                    next_ = kStageFiles;
                }
                StageFile f{next_, m};
                next_ += sectorsUp(m.size);
                if (next_ > FS_PHYS_ADDR - sectorsUp(r.size) || !writeFlash(stageFileAt(count_), f)) return;
                ++count_;
                bad_ = false;
            }

            Address address_{};
            Wire wire_;
            ::modules::FileHash hash_;
            uint32_t hold_[64];
            size_t held_ = 0;
            uint32_t left_ = 0, writeAt_ = 0, next_ = 0, imageAt_ = 0, got_ = 0;
            uint8_t count_ = 0;
            uint8_t flashMode_ = 0;
            bool firmware_ = false, ours_ = false, bad_ = false;
        };

        // --- the schedule -----------------------------------------------------------

        constexpr uint32_t kMinuteMs = 60 * 1000;
        constexpr uint32_t kHourMs = 60 * kMinuteMs;
        constexpr uint32_t kEveryMs = 12 * kHourMs;
        // For the panel to say what is coming before it goes away.
        constexpr uint32_t kNoticeMs = 1500;

        // Three kilobytes, and only while there is something to do.
        struct Work
        {
            LampBoard board;
            Flow flow{board, Self{kOwnBuild ? 0 : kRunning, FSTR("1"), FSTR("16x16x1")}};
        };
        static_assert(modules::kTargetEsp8266 == 1 && modules::kMatrix == (16u | 16u << 8 | 1u << 16),
                      "Self says which lamp this is in words");
        std::unique_ptr<Work> g_work;
        bool g_stepping = false;
        uint32_t g_nextMs = 0;
        uint8_t g_failures = 0;

        // A restart in the middle of a check is a crash nobody saw. RTC memory
        // outlives it, and the next check then waits a day: whatever is wrong,
        // the lamp does not go round in circles. Past the module guard's words.
        constexpr uint32_t kBusySlot = 48;
        constexpr uint32_t kBusyMagic = 0x53555044;
        void markBusy(bool on)
        {
            uint32_t v = on ? kBusyMagic : 0;
            ESP.rtcUserMemoryWrite(kBusySlot, &v, sizeof(v));
        }
        bool wasBusy()
        {
            uint32_t v = 0;
            return ESP.rtcUserMemoryRead(kBusySlot, &v, sizeof(v)) && v == kBusyMagic;
        }

        // Read by the panel's callbacks, which never interrupt loop().
        enum class Word : uint8_t { Nothing, Empty, Latest, Waiting, Busy, Error, FailedBefore };
        Word g_word = Word::Nothing;
        Error g_error = Error::None;
        Version g_offered = 0;
        uint32_t g_seenMs = 0; // the last answer that was the store's

        const __FlashStringHelper* errorText(Error e)
        {
            switch (e)
            {
            case Error::None: break;
            case Error::NoConnection: return F("магазин не отвечает");
            case Error::NotFound: return F("в магазине нет файла");
            case Error::Redirected: return F("магазин переехал на другой адрес");
            case Error::Refused: return F("магазин ответил не так, как ожидалось");
            case Error::Changed: return F("файл не тот, что подписан");
            case Error::BadFile: return F("файл обновления не читается");
            case Error::OtherLamp: return F("обновление для другой лампы");
            case Error::BadSignature: return F("подпись не от магазина");
            case Error::NoMemory: return F("не хватило памяти");
            case Error::Flash: return F("не удалось записать");
            case Error::TooLong: return F("загрузка шла слишком долго");
            }
            return F("ошибка");
        }

        void later(uint32_t nowMs, uint32_t ms) { g_nextMs = nowMs + ms; }

        void failed(uint32_t nowMs, Error e)
        {
            g_error = e;
            g_word = Word::Error;
            if (g_failures < UINT8_MAX) ++g_failures;
            later(nowMs, retryHours(g_failures) * kHourMs);
        }

        void start(uint32_t nowMs, bool asked)
        {
            g_work.reset(new (std::nothrow) Work);
            if (!g_work || !g_work->board.ready())
            {
                g_work.reset();
                return failed(nowMs, Error::NoMemory);
            }
            g_work->board.asked = asked;
            // A handshake blocks loop() for most of a second, but it yields, and
            // the core runs this while it does: the effect goes on.
            schedule_recurrent_function_us([]
            {
                if (g_stepping) app::lamp().render(millis());
                return bool(g_work);
            }, 2000);
            markBusy(true);
            g_word = Word::Busy;
            logInfo(F("Обновление: проверяю магазин"));
            g_work->flow.start(nowMs);
        }

        // A lamp that is off stays dark: nobody wants light at three in the
        // morning, and a dark lamp does not look hung.
        void goodbye()
        {
            app::Lamp& lamp = app::lamp();
            if (!lamp.isOn()) return;
            const uint32_t since = millis();
            for (bool running = true; running; delay(1))
            {
                running = drawGoodbye(lamp.overrideFrame(millis()), millis() - since);
                lamp.overrideBrightness(lamp.quietLimit(lamp.brightness()));
                lamp.render(millis());
            }
            delay(50); // the last frame reaches the strip
        }

        // The one way into a new firmware. Comes back only if it cannot be taken,
        // and then the caller drops it.
        void swap(LampBoard& board, const Release& r)
        {
            goodbye();
            // Known again only by this after the restart: did it take?
            store(kUpdateTried, r.version);
            store(kUpdateIssued, r.issued);
            hal::database().set(kUpdateNote, r.note);
            markBusy(false);
            hal::storage().flush();
            logInfo(String(F("Обновление: ставлю ")) + versionText(r.version));
            bool good = board.arm(r);
#ifdef LAMP_ROLLBACK
            // Copies the running firmware aside, some seconds; the hourglass stays.
            good = good && rollback::beforeRestart([]
            {
                app::Lamp& lamp = app::lamp();
                if (lamp.overriding()) static_cast<void>(lamp.overrideFrame(millis()));
                if (lamp.overriding()) lamp.overrideBrightness(lamp.quietLimit(lamp.brightness()));
                lamp.render(millis());
            });
#endif
            if (good)
            {
                ESP.restart();
                for (;;) delay(100); // it takes a moment, and drop() must not run in it
            }
            store(kUpdateTried, 0);
            app::lamp().endOverride();
        }

        void decided(uint32_t nowMs, const Flow& flow)
        {
            const Release& r = flow.release();
            g_offered = r.version;
            uint32_t wait = kEveryMs;
            switch (flow.decision())
            {
            case Decision::Stale: return failed(nowMs, Error::BadFile); // some cache's; it will catch up
            case Decision::UpToDate: g_word = Word::Latest; break;
            case Decision::Failed: g_word = Word::FailedBefore; break;
            case Decision::Offered: g_word = Word::Waiting; break;
            case Decision::Later:
            case Decision::Now:
            {
                g_word = Word::Waiting;
                const uint32_t now = unixTime();
                if (now != 0 && flow.due() > now && flow.due() - now < kEveryMs / 1000)
                    wait = (flow.due() - now) * 1000 + kMinuteMs;
                break;
            }
            }
            if (r.issued != stored(kUpdateIssued)) store(kUpdateIssued, r.issued);
            g_seenMs = nowMs;
            g_failures = 0;
            later(nowMs, wait);
        }

        void finish(uint32_t nowMs, Outcome o)
        {
            const Flow& flow = g_work->flow;
            switch (o)
            {
            case Outcome::Working: return;
            case Outcome::Ready:
                swap(g_work->board, flow.release());
                failed(nowMs, Error::Flash);
                logWarn(F("Обновление: не удалось подготовить замену, остаётся прежняя прошивка"));
                g_work->board.drop();
                g_work->board.light(false);
                break;
            case Outcome::Decided: decided(nowMs, flow); break;
            case Outcome::InUse:
                g_word = Word::Waiting;
                g_offered = flow.release().version;
                g_seenMs = nowMs;
                later(nowMs, 15 * kMinuteMs);
                break;
            case Outcome::Failed:
            {
                if (flow.error() == Error::NotFound && !flow.trusted())
                {
                    // The store has published no firmware yet: not a fault.
                    g_word = Word::Empty;
                    g_seenMs = nowMs;
                    g_failures = 0;
                    later(nowMs, kEveryMs);
                    break;
                }
                const Error e = g_work->board.outOfMemory() ? Error::NoMemory : flow.error();
                failed(nowMs, e);
                String s(F("Обновление: "));
                s += errorText(e);
                if (const int tls = g_work->board.tlsError()) s = s + F(" [TLS ") + tls + ']';
                logWarn(s);
                break;
            }
            }
            g_work.reset();
            markBusy(false);
            web::refresh();
        }

        // --- modules that came with this firmware ------------------------------

        uint32_t pieceLength(uint32_t at, uint32_t imageSize)
        {
            const uint32_t trailer = modules::trailerAt(imageSize);
            return at >= trailer ? uint32_t(modules::kTrailer) : min(uint32_t(modules::kChunkFile), trailer - at);
        }

        // The signature after the last piece waits up to 8 s for heap (kHeapWaitMs
        // in Store.cpp) and takes a second: giving up sooner wastes one of the
        // few attempts.
        constexpr uint32_t kSettleMs = 12000;

        bool settle(uint32_t before)
        {
            const uint32_t startMs = millis();
            while (modules::nextOffset() == before && modules::error() == nullptr && millis() - startMs < kSettleMs)
            {
                modules::tick(millis());
                delay(1);
            }
            return modules::error() == nullptr && modules::nextOffset() != before;
        }

        bool install(const StageFile& f, uint8_t* piece)
        {
            using namespace modules;
            for (uint32_t a = nextInstalled(0); a != 0; a = nextInstalled(a))
            {
                const Installed i = describe(a);
                if (i.id != f.file.id) continue;
                if (i.state == State::Ok && i.version == f.file.version) return true; // before a power cut
                // Nothing this firmware could run, and its place may be needed.
                if (i.state != State::Abi && i.state != State::Broken) break;
                requestRemove(i.id, true);
                modules::tick(millis());
                break;
            }
            Header h;
            if (!readFlash(f.at, h) || h.magic != kMagic || h.size > kMaxImage) return false;
            const uint32_t size = trailerAt(h.size) + kTrailer;
            if (size != f.file.size) return false;
            for (uint32_t at = 0; at < size;)
            {
                const uint32_t n = pieceLength(at, h.size);
                if (!ESP.flashRead(f.at + at, piece, (n + 3) & ~3u)) return false;
                if (!feed(at, true, piece, n, 0, n) || !settle(at)) return false;
                at += n;
            }
            return true;
        }
    }

    void installStagedModules()
    {
        StageHead h;
        if (!readFlash(kStage, h) || h.magic != kStageMagic) return;
        uint8_t attempt = 0;
        while (attempt < kStageTries && h.tries[attempt] == 0) ++attempt;
        // For the firmware that is running? Not if the swap never happened, or
        // the lamp has gone back to the previous one.
        if (h.version != kRunning || h.count > kStageMax || attempt == kStageTries) return forgetStage();
        const uint32_t zero = 0;
        writeFlash(kStage + offsetof(StageHead, tries) + attempt * 4, zero);

        std::unique_ptr<uint32_t[]> piece(new (std::nothrow) uint32_t[modules::kChunkFile / 4]);
        if (!piece) return;
        bool all = true;
        for (uint32_t i = 0; i < h.count; ++i)
        {
            StageFile f;
            const bool good = readFlash(stageFileAt(i), f) && install(f, reinterpret_cast<uint8_t*>(piece.get()));
            Serial.printf_P(PSTR("update: module %u of %u: %d\n"), unsigned(i + 1), unsigned(h.count), good);
            all &= good;
        }
        // The place of the copies removed now is free only after a restart, so
        // what did not fit gets another go. Modules join the catalogue at the
        // start as well.
        if (all) forgetStage();
#ifdef LAMP_ROLLBACK
        rollback::beforeRestart();
#endif
        ESP.restart();
    }

    void begin()
    {
        GyverDBFile& db = hal::database();
        // Off until the way back from a firmware that does not start (docs/
        // rollback.md) has been tried on a real lamp: then this becomes true.
        db.init(kUpdateAuto, false);
        db.init(kUpdateIssued, 0);
        db.init(kUpdateTried, 0);
        db.init(kUpdateFailed, 0);
        db.init(kUpdateDone, 0);
        db.init(kUpdateNote, "");

        if (const Version tried = stored(kUpdateTried))
        {
            store(kUpdateTried, 0);
            if (tried == kRunning)
            {
                store(kUpdateFailed, 0);
                store(kUpdateDone, tried);
                logInfo(String(F("Обновление: теперь прошивка ")) + versionText(tried));
            }
            else
            {
                store(kUpdateFailed, tried);
                logWarn(String(F("Обновление: версия ")) + versionText(tried) + F(" не заработала, осталась прежняя"));
            }
        }
        else if (const Version done = stored(kUpdateDone); done != 0 && done != kRunning)
        {
            // It ran, and something else runs now: the rollback took it back
            // after crashes, or the owner put in another by hand. Either way not
            // that one again by itself.
            store(kUpdateFailed, done);
            store(kUpdateDone, 0);
        }
        // Lamps switched on together after a power cut do not all ask at once.
        uint32_t wait = 3 * kMinuteMs + ESP.getChipId() % (10 * kMinuteMs);
        if (wasBusy())
        {
            logWarn(F("Обновление: лампа перезапустилась во время проверки, следующая через сутки"));
            markBusy(false);
            wait = 24 * kHourMs;
        }
        later(millis(), wait);
    }

    void tick(uint32_t nowMs)
    {
        g_inUse = g_patience.wait(nowMs, LampBoard::owner() || app::lamp().engaged());
        if (g_work)
        {
            g_stepping = true;
            const Outcome o = g_work->flow.step(nowMs);
            g_stepping = false;
            finish(millis(), o);
            return;
        }
        if (g_asked)
        {
            g_asked = false;
            g_word = Word::Busy;
            g_askedMs = nowMs;
            web::refresh();
        }
        const bool asked = g_askedMs != 0;
        if (asked && nowMs - g_askedMs < kNoticeMs) return;
        if (!asked && (kOwnBuild || int32_t(nowMs - g_nextMs) < 0)) return;
        // Closing the server would cut an upload short: it goes first.
        if (Update.isRunning() || modules::nextOffset() != 0 || modules::done()) return;
        g_askedMs = 0;

        if (!wifi::connected() || wifi::accessPointUp())
        {
            if (!asked) return later(nowMs, 10 * kMinuteMs);
            g_error = Error::NoConnection;
            g_word = Word::Error;
            web::refresh();
            return;
        }
        if (!asked && g_inUse) return later(nowMs, 15 * kMinuteMs);
        start(nowMs, asked);
    }

    bool light() { return g_light; }

    bool working() { return bool(g_work); }

    void request() { g_asked = true; }

    bool ownBuild() { return kOwnBuild; }

    String status()
    {
        String s(F("Версия " LAMP_VERSION));
        if (kOwnBuild) s += F(", собственная сборка: сама не проверяет и не обновляется.");
        else if (stored(kUpdateDone) == kRunning && !hal::database().get(kUpdateNote).toString().isEmpty())
            s = s + F(". Новое: ") + hal::database().get(kUpdateNote).toString();
        else s += '.';
        s += ' ';

        const bool byItself = !kOwnBuild && hal::database().get(kUpdateAuto).toBool();
        switch (g_word)
        {
        case Word::Nothing: break;
        case Word::Empty: s += F("Обновлений в магазине пока нет."); break;
        case Word::Latest: s += F("Новее в магазине нет."); break;
        case Word::Waiting:
            s = s + F("Есть версия ") + versionText(g_offered);
            s += byItself ? F(", лампа поставит её сама в одну из ближайших ночей.") : F(", её поставит кнопка ниже.");
            break;
        case Word::Busy: s += F("Проверяю. Если есть новая версия, лампа поставит её: панель закроется на пару минут, "
                                  "потом картинка замрёт секунд на десять. Не выключай лампу из розетки."); break;
        case Word::Error:
            s = s + F("Не получилось: ") + errorText(g_error) + '.';
            if (!kOwnBuild) s += F(" Лампа попробует ещё раз сама.");
            break;
        case Word::FailedBefore:
            s = s + F("Версия ") + versionText(g_offered) + F(" на этой лампе не заработала, осталась прежняя.");
            break;
        }
        if (g_seenMs != 0) s = s + F(" Проверено ") + (millis() - g_seenMs) / kHourMs + F(" ч назад.");
        return s;
    }
}

#endif
