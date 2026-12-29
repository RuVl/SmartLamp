#ifdef LAMP_ROLLBACK
#include "Rollback.h"

#include <Arduino.h>

extern "C" {
#include <eboot_command.h>
}

#include "Flow.h"
#include "hal/PowerOns.h"

namespace rollback
{
    namespace
    {
        // As long as the module guard's: a crash may take minutes to come round.
        constexpr uint32_t kWellMs = 300000;

        struct SdkFlash
        {
            void (*during)() = nullptr;

            bool read(uint32_t at, uint32_t* words, uint32_t bytes) { return ESP.flashRead(at, words, bytes); }
            bool write(uint32_t at, const uint32_t* words, uint32_t bytes) { return ESP.flashWrite(at, words, bytes); }
            bool erase(uint32_t at) { return ESP.flashEraseSector(at / kSector); }
            void pause()
            {
                yield();
                if (during != nullptr) during();
            }
        };

        State g_state = State::Settled;
        uint32_t g_slot = 0;      // this start's place in the record
        bool g_reached = false, g_late = false, g_survived = false;

        // Once per start: a word of flash is written once.
        void note(bool& noted, uint32_t offset)
        {
            if (noted) return;
            noted = true;
            SdkFlash f;
            setFlag(f, offset, g_slot);
        }
        void survived() { note(g_survived, offsetof(Record, survived)); }
    }

    void begin()
    {
        SdkFlash f;
        Record r;
        uint32_t running;
        if (!f.read(kJournal, &r.magic, sizeof(r)) || !readId(f, kImage, running) || !valid(r)) return;
        if (running == r.savedId)
        {
            if (orders(r) != 0) g_state = State::Returned;
            return;
        }
        if (!onTrial(r, running)) return;
        if (r.started[0] == kErased)
        {
            // Without its mark there is no trial, whatever the record says.
            Serial.println(F("rollback: the guard has not counted this start"));
            return;
        }
        g_state = State::Trial;
        while (g_slot + 1 < kMaxStarts && r.started[g_slot + 1] != kErased) ++g_slot;
        Serial.printf_P(PSTR("rollback: new firmware on trial, start %u\n"), unsigned(g_slot + 1));
    }

    void tick(uint32_t nowMs, bool online)
    {
        if (g_state != State::Trial) return;
        note(g_reached, offsetof(Record, reached));
        if (nowMs >= hal::kStayedMs) note(g_late, offsetof(Record, late));
        if (nowMs < kWellMs) return;
        survived(); // no WiFi is no verdict: the router may be the one that is off
        if (!online) return;
        SdkFlash f;
        setFlag(f, offsetof(Record, good), 0);
        g_state = State::Settled;
        Serial.println(F("rollback: the new firmware stays"));
    }

    State state() { return g_state; }

    bool beforeRestart(void (*during)())
    {
        eboot_command staged;
        if (eboot_command_read(&staged) != 0 || staged.action != ACTION_COPY_RAW || staged.args[1] != kImage)
        {
            if (g_state == State::Trial) survived(); // whoever restarts on purpose has not crashed
            return true;
        }
        // An image so large that it reaches into the copy's megabyte: saving
        // would destroy what is about to be installed.
        if (staged.args[0] < kStageFloor || staged.args[2] > kImageSize) return false;

        SdkFlash f;
        f.during = during;
        uint32_t trialId;
        if (!readId(f, staged.args[0], trialId)) return false;
        Record r;
        uint32_t pieces[2 * kPiece / 4];
        const uint32_t startMs = millis();
        const bool ok = setAside(f, trialId, r, pieces);
        Serial.printf_P(PSTR("rollback: running firmware set aside: %d, %u ms\n"), ok, unsigned(millis() - startMs));
        return ok;
    }

    void dropStaged() { eboot_command_clear(); }
}
#endif
