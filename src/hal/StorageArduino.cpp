// Settings: GyverDB on LittleFS.
//
// Writes are deferred (core/SaveTimer.h): a LittleFS write holds loop() for
// ~190 ms, a visible freeze of the matrix. GyverDBFile's own timer starts at
// the first change and is not restarted by later ones, so a slider dragged for
// a minute froze the lamp every ten seconds. Its timer is switched off
// (Settings ticks the database itself, so it cannot simply go uncalled) and
// the timing is ours.

#include "hal/Storage.h"
#include "hal/Database.h"
#include "core/SaveTimer.h"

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

        // Fed from the database's change callback, which the panel triggers
        // from the SDK's sys context. That context never preempts loop() on
        // the ESP8266, so tick() reads this without a race.
        core::SaveTimer g_save;

        void noteChange(size_t) { g_save.changed(millis()); }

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
            void tick(bool dark) override
            {
                if (!mounted_) return;
                if (!g_save.pending() && db.dirty()) noteChange(0); // a new key: counts from when it is first seen
                if (g_save.take(millis(), dark)) db.update();
            }

            void saveSoon() override { g_save.urgent(millis()); }

            void flush() override
            {
                if (!mounted_) return;
                g_save.clear();
                db.update();
            }

        private:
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
