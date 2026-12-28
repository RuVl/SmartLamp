// Settings: GyverDB on LittleFS.
//
// Writes wait for the values to settle: a change reaches flash once nothing
// has changed for kWriteDelayMs. A LittleFS write holds loop() for ~190 ms,
// a visible freeze of the matrix. GyverDBFile's own timer starts at the first
// change and is not restarted by later ones, so a slider dragged for a minute
// froze the lamp every ten seconds. Its timer is switched off (Settings ticks
// the database itself, so it cannot simply go uncalled) and the timing is kept
// here.

#include "hal/Storage.h"
#include "hal/Database.h"

#include <Arduino.h>
#include <GyverDBFile.h>
#include <LittleFS.h>

namespace hal
{
    namespace
    {
        // GyverDBFile with its "unsaved changes" flag in view: the change
        // callback misses new keys (an effect's parameters on its first
        // activation), the flag does not.
        class LampDb final : public GyverDBFile
        {
        public:
            using GyverDBFile::GyverDBFile;
            [[nodiscard]] bool dirty() const { return _update; }
        };

        constexpr const char* kFile = "/lamp.db";
        LampDb db(&LittleFS, kFile);

        // Set from the database's change callback, which the panel triggers
        // from the SDK's sys context. That context never preempts loop() on
        // the ESP8266, so tick() reads these without a race.
        bool g_pending = false;
        uint32_t g_firstChangeMs = 0;
        uint32_t g_lastChangeMs = 0;

        void noteChange(size_t)
        {
            const uint32_t now = millis();
            if (!g_pending)
            {
                g_pending = true;
                g_firstChangeMs = now;
            }
            g_lastChangeMs = now;
        }

        class DbStorage final : public Storage
        {
        public:
            void begin() override
            {
                mounted_ = LittleFS.begin();
                if (!mounted_) {
                    // Say it once, loudly. Without this the only symptom is
                    // "File system is not mounted" from vfs_api every time
                    // the deferred write fires — ten seconds apart, forever.
                    Serial.println(F("storage: LittleFS mount FAILED — settings will not persist"));
                    return;
                }
                FSInfo fi;
                LittleFS.info(fi);
                Serial.printf("storage: LittleFS %u/%u KB used\n",
                              unsigned(fi.usedBytes / 1024), unsigned(fi.totalBytes / 1024));
                // By the file and not by what was read from it: settings that
                // would not load once are no reason to take the lamp for new.
                File file = LittleFS.open(kFile, "r");
                const bool empty = !file || file.size() == 0;
                file.close();
                db.begin();
                nothingSaved_ = empty && db.length() == 0;
                // After begin(): reading the file reports every key as changed.
                db.onChange(noteChange);
                db.setTimeout(UINT32_MAX); // never by itself; see the top of the file
            }

            bool nothingSaved() override { return nothingSaved_; }

            int32_t getInt(uint32_t key, int32_t fallback) override
            {
                if (!db.has(key)) return fallback;
                return db.get(key);
            }

            void setInt(uint32_t key, int32_t value) override { db.set(key, value); }
            void initInt(uint32_t key, int32_t value) override { db.init(key, value); }

            const char* getString(uint32_t key, const char* fallback) override
            {
                if (!db.has(key)) return fallback;
                scratch_ = db.get(key).toString();
                return scratch_.c_str();
            }

            void setString(uint32_t key, const char* value) override { db.set(key, value); }

            void remove(uint32_t key) override { db.remove(key); }

            // With no filesystem the database still works in RAM — the lamp
            // runs on defaults — but nothing is written, so nothing spams.
            void tick() override
            {
                if (!mounted_) return;
                if (!g_pending)
                {
                    if (!db.dirty()) return;
                    noteChange(0); // a new key: counts from when it is first seen
                }
                const uint32_t now = millis();
                if (now - g_lastChangeMs < kWriteDelayMs && now - g_firstChangeMs < kMaxDelayMs) return;
                flush();
            }

            void flush() override
            {
                if (!mounted_) return;
                g_pending = false;
                db.update();
            }

        private:
            // Ten seconds of quiet before anything reaches flash.
            static constexpr uint16_t kWriteDelayMs = 10000;
            // A value that never settles (a slider held in motion) still
            // reaches flash once a minute, so a power cut loses at most that.
            static constexpr uint32_t kMaxDelayMs = 60000;

            bool mounted_ = false;
            bool nothingSaved_ = false;
            String scratch_;
        };
    }

    Storage& storage()
    {
        static DbStorage instance;
        return instance;
    }

    GyverDBFile& database() { return db; }
}
