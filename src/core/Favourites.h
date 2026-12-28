#pragma once
// The effects the owner marked, and which one comes next.
//
// By id (core/Registry.h), never by position: an effect from the store may be
// removed and installed again, and the catalogue shifts with every one of
// them. An id that is not in the registry right now is skipped but keeps its
// place, so the mark is still there when the effect comes back.
//
// A plain value: the lamp loads it from the settings when it needs one, and
// nothing of it stays in RAM.

#include <stdint.h>

#include "Registry.h"

namespace core
{
    class Favourites
    {
    public:
        static constexpr uint8_t kMax = 16;

        uint32_t ids[kMax] = {}; // 0: a free place

        [[nodiscard]] bool has(uint32_t id) const;

        // Whether another effect can be marked. The places of removed effects
        // count as free once nothing else is.
        [[nodiscard]] bool hasRoom() const;

        // False if there is no room.
        bool set(uint32_t id, bool on);

        // The marked effects that are on the lamp now.
        [[nodiscard]] uint8_t present() const;

        // The marked effect after `current` in catalogue order, wrapping;
        // `current` need not be marked itself. nullptr if there is no other.
        [[nodiscard]] const EffectInfo* next(const EffectInfo* current) const;

        // Any marked effect but `current`, picked by `random`; nullptr if
        // there is no other.
        [[nodiscard]] const EffectInfo* shuffled(const EffectInfo* current, uint32_t random) const;

    private:
        // The place holding `id`; kMax if none.
        [[nodiscard]] uint8_t find(uint32_t id) const;
        [[nodiscard]] uint8_t place() const;
    };

    // When the lamp changes effect by itself. millis() may wrap.
    class Carousel
    {
    public:
        // What the owner chooses from, in minutes; 0 is off.
        static constexpr uint8_t kSteps[] = {0, 5, 15, 30, 60};

        // Up to the nearest choice: any number may arrive over MQTT.
        static uint8_t allowed(int32_t minutes);

        // True when it is time. Call it all the time: while the carousel must
        // stand still (`run` false or `minutes` 0) the count stays at zero.
        bool due(uint32_t nowMs, uint8_t minutes, bool run);

    private:
        uint32_t sinceMs_ = 0;
    };
}
