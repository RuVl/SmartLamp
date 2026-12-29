#include "Favourites.h"

namespace core
{
    uint8_t Favourites::find(uint32_t id) const
    {
        uint8_t i = 0;
        while (i < kMax && ids[i] != id) ++i;
        return i;
    }

    uint8_t Favourites::place() const
    {
        const uint8_t free = find(0);
        if (free < kMax) return free;
        for (uint8_t i = 0; i < kMax; ++i)
            if (Registry::byId(ids[i]) == nullptr) return i;
        return kMax;
    }

    bool Favourites::has(uint32_t id) const { return id != 0 && find(id) < kMax; }

    bool Favourites::hasRoom() const { return place() < kMax; }

    bool Favourites::set(uint32_t id, bool on)
    {
        if (id == 0) return false;
        const uint8_t at = find(id);
        if (on == (at < kMax)) return true;
        const uint8_t to = on ? place() : at;
        if (to >= kMax) return false;
        ids[to] = on ? id : 0;
        return true;
    }

    uint8_t Favourites::present() const
    {
        uint8_t n = 0;
        for (const uint32_t id : ids)
            if (id != 0 && Registry::byId(id) != nullptr) ++n;
        return n;
    }

    const EffectInfo* Favourites::next(const EffectInfo* current) const
    {
        const EffectInfo* e = current;
        for (uint16_t i = Registry::count(); i > 0; --i)
        {
            e = Registry::next(e);
            if (e == nullptr || e == current) return nullptr;
            if (has(e->id())) return e;
        }
        return nullptr;
    }

    const EffectInfo* Favourites::shuffled(const EffectInfo* current, uint32_t random) const
    {
        uint8_t others = present();
        if (current != nullptr && has(current->id())) --others;
        if (others == 0) return nullptr;
        const EffectInfo* e = current;
        // From `current` on, so the walk never gets back to it.
        for (uint32_t skip = random % others + 1; skip > 0; --skip) e = next(e);
        return e;
    }

    uint8_t Carousel::allowed(int32_t minutes)
    {
        for (const uint8_t step : kSteps)
            if (minutes <= step) return step;
        return kSteps[sizeof(kSteps) - 1];
    }

    bool Carousel::due(uint32_t nowMs, uint8_t minutes, bool run)
    {
        if (!run || minutes == 0)
        {
            sinceMs_ = nowMs;
            return false;
        }
        if (nowMs - sinceMs_ < minutes * 60000u) return false;
        sinceMs_ = nowMs;
        return true;
    }
}
