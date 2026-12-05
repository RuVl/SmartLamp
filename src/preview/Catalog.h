#pragma once
// The only place the preview reads names and labels out of the registry.
//
// How effect names, parameter labels and options are stored is a firmware
// concern (RAM vs flash) and may change; the preview wants plain strings.
// Everything that touches EffectInfo/Param string accessors or the tag goes
// through these functions, so a change in that storage is a change here only.

#include <string>

#include "core/Param.h"
#include "core/Registry.h"

namespace preview
{
    // On the host Flash is a plain pointer; see core/Flash.h.
    inline std::string str(core::Flash f) { return f.empty() ? std::string() : std::string(f.ptr()); }

    inline std::string effectName(const core::EffectInfo& info) { return str(info.name()); }

    inline std::string effectTag(const core::EffectInfo& info) { return str(core::categoryName(info.category())); }

    inline std::string paramKey(const core::Param& p) { return str(p.key()); }
    inline std::string paramLabel(const core::Param& p) { return str(p.label()); }
    inline std::string paramOptions(const core::Param& p) { return str(p.options()); }

    // Looked up by our own comparison rather than Registry::find(), so the
    // lookup does not depend on how find() compares stored names.
    inline const core::EffectInfo* findEffect(const std::string& name)
    {
        for (const core::EffectInfo* e = core::Registry::head(); e != nullptr; e = e->next())
            if (effectName(*e) == name) return e;
        return nullptr;
    }
}
