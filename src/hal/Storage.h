#pragma once
// Persistent settings.
//
// Backed by GyverDB over LittleFS. Writes are deferred: the
// value changes in memory immediately and reaches flash once nothing has
// moved for a while (or a minute after the first unsaved change), so dragging
// a slider costs one erase cycle and one ~200 ms pause of loop(), not fifty.
// saveSoon() shortens the wait for a change that is complete in itself.

#include <stdint.h>

#include "core/Flash.h"

namespace hal
{
    class Storage
    {
    public:
        virtual ~Storage() = default;

        virtual void begin() = 0;

        // True if there was not a single key when begin() opened the storage:
        // a lamp nobody has ever run. Stays true until the next start.
        virtual bool nothingSaved() = 0;

        virtual int32_t getInt(uint32_t key, int32_t fallback) = 0;

        virtual void setInt(uint32_t key, int32_t value) = 0;

        // Creates the key with `value` if it does not exist yet. The web panel
        // binds widgets to keys, so a key has to exist before it can be shown.
        virtual void initInt(uint32_t key, int32_t value) = 0;

        virtual const char* getString(uint32_t key, const char* fallback) = 0;

        virtual void setString(uint32_t key, const char* value) = 0;

        virtual void remove(uint32_t key) = 0;

        // Called every loop; performs the deferred write when due. `dark`: the
        // matrix shows nothing at the moment, so a pause would go unseen.
        virtual void tick(bool dark) = 0;

        // The change just made should survive the plug being pulled: written
        // within two seconds. Only sets a flag, safe from the sys context.
        virtual void saveSoon() = 0;

        // Forces the pending write out now. Used before a reconnect or a reboot.
        virtual void flush() = 0;
    };

    Storage& storage();

    // Stable key for a parameter of an effect: hash("<effect>.<param>").
    // Keys of different effects never collide, so a parameter named "speed" can
    // exist in every effect without a prefix.
    //
    // Streamed from the effect's id, which is hash("<effect>") (core/Flash.h):
    // the result is bit-for-bit the hash of the joined string, so settings
    // saved before effects had ids are still found.
    inline uint32_t paramKey(uint32_t effectId, core::Flash param)
    {
        uint32_t h = effectId;
        h ^= uint8_t('.');
        h *= core::kFnvPrime;
        return core::fnv1a(param, h);
    }
}
