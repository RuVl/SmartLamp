#pragma once
// Which effect the lamp comes up with.

#include "core/Registry.h"

namespace app
{
    // The plainest effect there is, and always part of the firmware: what the
    // lamp draws when it must not draw what was chosen.
    constexpr uint32_t kPlainEffect = core::fnv1a("Белый свет");

    // `plain`: the lamp has crashed again and again (modules/Guard.h). Then the
    // saved choice is not even constructed: it may be what crashes, and a lamp
    // that restarts before its WiFi is up is one nobody can repair.
    inline const core::EffectInfo* startingEffect(uint32_t saved, bool plain)
    {
        const core::EffectInfo* e = core::Registry::byId(plain ? kPlainEffect : saved);
        return e != nullptr ? e : core::Registry::fallback();
    }
}
