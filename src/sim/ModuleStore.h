#pragma once
// The lamp's module store (src/modules/Store.cpp) as the simulator has it: the
// same HTTP answers, the same order rules and error texts, over an image of the
// first megabyte of flash kept in a file.
//
// Written against the format (modules/Format.h) and the HTTP contract, not
// shared with the lamp's code: tools/store_check.py runs one set of checks over
// both, and two implementations that agree say more than one compared with
// itself.
//
// A module is machine code of the lamp's processor, so it is stored and listed
// but not run. In the catalogue its place is taken by the same effect compiled
// into the simulator, or, if there is none of that id, by a plain stand-in
// under the module's own name.

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "Crypto.h"
#include "core/Registry.h"
#include "modules/Format.h"
#include "modules/Guard.h"

namespace sim
{
    struct StoreOptions
    {
        std::string dir;             // where flash.bin and rtc.json live
        uint32_t firmware = 0;       // bytes, rounded up to sectors
        std::string version;         // of the firmware
        std::vector<RsaKey> keys;    // either one is good
        bool storeLamp = false;      // the store's effects are not built in
        bool noSpace = false;        // every install finds the flash full
        std::string crashEffect;     // this one takes the lamp down...
        uint32_t crashMs = 3000;     // ...after running for this long
    };

    // Why the lamp starts.
    enum class Boot : uint8_t { PowerOn, Restart, Crash };

    class ModuleStore
    {
    public:
        // The last start was one too many: no modules now, and a plain effect.
        bool skipped() const { return skipped_; }

        // Before app::lamp().begin(), which looks up the saved effect. `reboot`
        // restarts the simulated lamp and may not return.
        void begin(StoreOptions options, Boot boot, std::function<void(Boot)> reboot);
        void tick(uint32_t nowMs);

        // One piece of a file. False: busy, or not the piece expected.
        bool feed(uint32_t at, const std::string& piece, bool more);
        // A piece broke off on the way: the install waits, then gives up.
        void brokenOff();
        // Each is carried out by tick() and ends in a restart (a removal with
        // `more` does not). False: busy with something else.
        bool requestRemove(uint32_t id, bool more);
        bool requestEnable(uint32_t id);
        bool requestRestart();
        void setDeveloper(bool on);

        std::string stateJson() const;

    private:
        enum class Step : uint8_t { Idle, Waiting, Ready, Done };
        enum class Request : uint8_t { None, Remove, Enable, Restart };

        // --- the first megabyte ---
        modules::Header header(uint32_t at) const;
        uint32_t word(uint32_t at) const;
        void eraseSector(uint32_t at);
        void write(uint32_t at, const void* data, size_t len);
        void overwrite(uint32_t at, uint32_t value);
        void save(uint32_t at, size_t len);
        bool present(uint32_t at, modules::Header& h, bool leaving) const;
        // The installed modules by offset: 0 first, then what came back. With
        // `leaving`, also the removed ones whose sectors are not free yet.
        uint32_t next(uint32_t at, bool leaving = false) const;
        uint32_t find(uint32_t id, uint32_t except) const;
        uint32_t place(uint32_t size) const;
        uint32_t imageCrc(uint32_t at, uint32_t size) const;

        // --- an install ---
        const char* start();
        const char* writePiece();
        const char* finish();
        void fail(const char* why);
        void restartSoon();
        bool ask(Request request, uint32_t id, bool more);
        const char* carryOut(Request request);

        // --- the catalogue ---
        void hideStoreEffects();
        void offer(uint32_t at, const modules::Header& h);
        const core::EffectDesc* descriptorOf(uint32_t at, const modules::Header& h);
        std::string nameOf(uint32_t at, const modules::Header& h) const;
        const char* stateOf(uint32_t at, const modules::Header& h) const;
        void eraseSettings(uint32_t at, const modules::Header& h);

        // --- crashes ---
        // True if modules may be loaded this time.
        bool guard(Boot boot);
        void saveGuard() const;
        std::string note() const;

        StoreOptions options_;
        std::function<void(Boot)> reboot_;
        std::vector<uint8_t> flash_;
        int file_ = -1;
        uint32_t firmwareEnd_ = 0;

        modules::GuardRecord guard_{};
        bool guardArmed_ = false;
        bool skipped_ = false; // no module loaded this time

        std::set<uint32_t> builtin_;
        std::map<uint32_t, const core::EffectDesc*> compiled_; // the store's effects this build has

        Step step_ = Step::Idle;
        std::string piece_;
        uint32_t pieceAt_ = 0;
        bool more_ = false;
        uint32_t next_ = 0;
        const char* error_ = "";
        uint32_t nowMs_ = 0;
        uint32_t touchedMs_ = 0;
        uint32_t doneMs_ = 0; // 0 until the first tick in Step::Done

        modules::Header header_{};
        uint32_t target_ = 0;
        uint32_t crc_ = 0;
        std::string received_; // the file so far, for the signature

        Request request_ = Request::None;
        uint32_t requestId_ = 0;
        bool requestMore_ = false;
        bool changed_ = false; // until the restart, which is a new process

        uint32_t shownId_ = 0;
        uint32_t shownSinceMs_ = 0;
    };
}
