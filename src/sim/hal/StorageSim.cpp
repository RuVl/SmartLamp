#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unordered_map>

#include <ArduinoJson.h>

#include "SimStorage.h"
#include "hal/Storage.h"

namespace hal
{
    namespace
    {
        // Not every slider step: the file is written once things settle.
        constexpr auto kWriteDelay = std::chrono::milliseconds(300);

        class SimStorage final : public Storage
        {
        public:
            void begin() override
            {
            }

            void tick() override
            {
                if (dirty_ && Clock::now() - changedAt_ >= kWriteDelay) flush();
            }

            void flush() override
            {
                if (!dirty_ || path_.empty()) return;
                dirty_ = false;
                JsonDocument doc;
                for (const auto& [key, value] : ints_) doc["ints"][std::to_string(key)] = value;
                for (const auto& [key, value] : strings_) doc["strings"][std::to_string(key)] = value;
                // Beside it and over it: killed half way, the old file is whole.
                const std::string fresh = path_ + ".new";
                std::ofstream out(fresh);
                serializeJson(doc, out);
                out.close();
                if (!out || std::rename(fresh.c_str(), path_.c_str()) != 0) perror(path_.c_str());
            }

            void load(const std::string& path)
            {
                path_ = path;
                std::ifstream in(path);
                JsonDocument doc;
                if (!in || deserializeJson(doc, in)) return;
                for (JsonPair p : doc["ints"].as<JsonObject>())
                    ints_[key(p.key().c_str())] = p.value().as<int32_t>();
                for (JsonPair p : doc["strings"].as<JsonObject>())
                    strings_[key(p.key().c_str())] = p.value().as<const char*>();
            }

            void remove(uint32_t key)
            {
                if (ints_.erase(key) + strings_.erase(key) != 0) touch();
            }

            int32_t getInt(uint32_t key, int32_t fallback) override
            {
                const auto it = ints_.find(key);
                return it != ints_.end() ? it->second : fallback;
            }

            void setInt(uint32_t key, int32_t value) override
            {
                ints_[key] = value;
                touch();
            }

            void initInt(uint32_t key, int32_t value) override
            {
                if (!ints_.count(key)) setInt(key, value);
            }

            const char* getString(uint32_t key, const char* fallback) override
            {
                const auto it = strings_.find(key);
                return it != strings_.end() ? it->second.c_str() : fallback;
            }

            void setString(uint32_t key, const char* value) override
            {
                strings_[key] = value;
                touch();
            }

            void remove(uint32_t key) override
            {
                ints_.erase(key);
                strings_.erase(key);
            }

        private:
            using Clock = std::chrono::steady_clock;

            static uint32_t key(const char* text) { return uint32_t(strtoul(text, nullptr, 10)); }

            void touch()
            {
                if (!dirty_) changedAt_ = Clock::now();
                dirty_ = true;
            }

            std::string path_;
            bool dirty_ = false;
            Clock::time_point changedAt_;
            std::unordered_map<uint32_t, int32_t> ints_;
            std::unordered_map<uint32_t, std::string> strings_;
        };
    }

    namespace
    {
        SimStorage& instance()
        {
            static SimStorage s;
            return s;
        }
    }

    Storage& storage() { return instance(); }

    void simStorageFile(const std::string& path) { instance().load(path); }

    void simErase(uint32_t key) { instance().remove(key); }

    // database is needed only for net
}
