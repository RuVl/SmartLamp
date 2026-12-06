#pragma once
// The effect carousel: which effect comes next when the lamp changes effects
// by itself on a timer. Lamp owns the timer and the owner's marks; this is
// only the choice, kept here so the host tests can check it against the real
// catalogue.

#include <stdint.h>

#include "Registry.h"

namespace core
{
    // The carousel's intervals; index 0 is "off". The panel's "Карусель, мин"
    // Select lists them in this order and the database keeps the index, so a
    // new interval goes at the end. A chain, not a table: a table indexed at
    // run time would sit in DRAM.
    constexpr uint8_t kCarouselSteps = 8;

    constexpr uint32_t carouselPeriodMs(uint8_t index)
    {
        return index == 1 ? 30000u
             : index == 2 ? 60000u
             : index == 3 ? 180000u
             : index == 4 ? 300000u
             : index == 5 ? 600000u
             : index == 6 ? 1800000u
             : index == 7 ? 3600000u
             : 0u; // off, or an index stored by a newer firmware
    }

    // The effect after `current` in catalogue order, wrapping, among those
    // `marked(info)` accepts. With nothing marked anywhere the carousel walks
    // the current effect's category instead, so it does something useful
    // before the owner has picked a single effect. Null when there is nothing
    // else to switch to (the only candidate is `current` itself).
    //
    // `current` need not be a candidate: after a manual pick the carousel
    // carries on from wherever the owner left it.
    template <typename Marked>
    const EffectInfo* carouselNext(const EffectInfo* current, Marked&& marked)
    {
        if (current == nullptr) return nullptr;
        bool any = false;
        for (const EffectInfo* e = Registry::head(); e != nullptr && !any; e = e->next()) any = marked(e);

        const Category category = current->category();
        const EffectInfo* e = current;
        for (uint16_t n = Registry::count(); n > 1; --n)
        {
            e = Registry::next(e);
            if (any ? marked(e) : e->category() == category) return e;
        }
        return nullptr;
    }
}
