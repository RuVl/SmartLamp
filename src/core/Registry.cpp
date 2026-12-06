#include "Registry.h"

namespace core
{
    namespace
    {
        // Function-local static: the list exists before the first registrar runs,
        // whatever order the translation units are initialised in.
        EffectInfo*& listHead()
        {
            static EffectInfo* head = nullptr;
            return head;
        }

        // Catalogue order: category first, then name.
        bool before(const EffectInfo& a, const EffectInfo& b)
        {
            if (a.category() != b.category()) return a.category() < b.category();
            return a.name().compare(b.name()) < 0;
        }
    }

    Flash categoryName(Category c)
    {
        switch (c)
        {
        case Category::Light: return FSTR("Свет");
        case Category::Flame: return FSTR("Пламя");
        case Category::Water: return FSTR("Вода");
        case Category::Sky: return FSTR("Небо");
        case Category::Space: return FSTR("Космос");
        case Category::Patterns: return FSTR("Узоры");
        case Category::Geometry: return FSTR("Геометрия");
        case Category::Particles: return FSTR("Частицы");
        case Category::Simulation: return FSTR("Симуляции");
        case Category::Text: return FSTR("Текст и время");
        case Category::System: return FSTR("Система");
        }
        return FSTR("?");
    }

    EffectInfo::EffectInfo(const EffectDesc& desc) noexcept : desc_(&desc)
    {
        Registry::add(*this);
    }

    void Registry::add(EffectInfo& info) noexcept
    {
        // Sorted insert, so the order does not depend on which object file the
        // linker happened to put first. A handful of comparisons per effect at
        // startup.
        EffectInfo** slot = &listHead();
        while (*slot != nullptr && !before(info, **slot)) slot = &(*slot)->next_;
        info.next_ = *slot;
        *slot = &info;
    }

    const EffectInfo* Registry::head() { return listHead(); }

    uint16_t Registry::count()
    {
        uint16_t n = 0;
        for (const EffectInfo* e = head(); e != nullptr; e = e->next()) ++n;
        return n;
    }

    const EffectInfo* Registry::find(const char* name)
    {
        if (name == nullptr) return nullptr;
        for (const EffectInfo* e = head(); e != nullptr; e = e->next())
            if (e->name().equals(name)) return e;
        return nullptr;
    }

    const EffectInfo* Registry::byId(uint32_t id)
    {
        for (const EffectInfo* e = head(); e != nullptr; e = e->next())
            if (e->id() == id) return e;
        return nullptr;
    }

    const EffectInfo* Registry::at(uint16_t index)
    {
        for (const EffectInfo* e = head(); e != nullptr; e = e->next())
            if (index-- == 0) return e;
        return nullptr;
    }

    const EffectInfo* Registry::fallback()
    {
        for (const EffectInfo* e = head(); e != nullptr; e = e->next())
            if (e->category() != Category::System) return e;
        return head();
    }

    const EffectInfo* Registry::next(const EffectInfo* info)
    {
        if (info == nullptr || info->next() == nullptr) return head();
        return info->next();
    }

    const EffectInfo* Registry::prev(const EffectInfo* info)
    {
        const EffectInfo* last = nullptr;
        for (const EffectInfo* e = head(); e != nullptr; e = e->next())
        {
            if (e == info && last != nullptr) return last;
            last = e;
        }
        return last; // info was the head (or unknown): wrap to the tail
    }

    uint16_t Registry::count(Category c)
    {
        uint16_t n = 0;
        for (const EffectInfo* e = head(); e != nullptr; e = e->next())
            if (e->category() == c) ++n;
        return n;
    }

    const EffectInfo* Registry::first(Category c) { return at(c, 0); }

    const EffectInfo* Registry::at(Category c, uint16_t n)
    {
        for (const EffectInfo* e = head(); e != nullptr; e = e->next())
            if (e->category() == c && n-- == 0) return e;
        return nullptr;
    }

    uint16_t Registry::indexInCategory(const EffectInfo* info)
    {
        if (info == nullptr) return 0;
        uint16_t n = 0;
        for (const EffectInfo* e = head(); e != nullptr && e != info; e = e->next())
            if (e->category() == info->category()) ++n;
        return n;
    }

    bool Registry::categoryByName(const char* name, Category& out)
    {
        for (uint8_t i = 0; i < kCategoryCount; ++i)
        {
            if (categoryName(Category(i)).equals(name))
            {
                out = Category(i);
                return true;
            }
        }
        return false;
    }
}
