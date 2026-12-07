#pragma once
// Finding an effect by part of its name, as the owner types it in the panel:
// «огн», «ДЫМ», «звезды».

#include "Registry.h"

namespace core
{
    // Whether `name` contains `query`, both UTF-8: case is ignored for Latin
    // and Cyrillic, ё counts as е, and spaces around the query do not count.
    // An empty query matches nothing.
    bool nameContains(const char* name, const char* query);

    // The next effect after `after` in catalogue order whose name contains
    // `query`, wrapping round; `after` itself comes last, so asking again with
    // the same query walks through all the matches. Null when none matches.
    const EffectInfo* findEffect(const char* query, const EffectInfo* after);
}
