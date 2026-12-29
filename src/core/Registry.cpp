#include "Registry.h"

namespace core
{
    namespace
    {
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
        case Category::Scenes: return FSTR("Сцены");
        case Category::Blends: return FSTR("Переливы");
        case Category::Simulation: return FSTR("Симуляции");
        case Category::Text: return FSTR("Текст и время");
        case Category::System: return FSTR("Система");
        }
        return FSTR("?");
    }

    // Zero-initialised, so it is ready before the first REGISTER_EFFECT
    // constructor runs, whatever order the translation units start in.
    EffectInfo Registry::table_[kEffectCapacity];
    uint16_t Registry::count_ = 0;
    uint16_t Registry::offered_ = 0;
    bool Registry::overflow_ = false;

    const EffectInfo* EffectInfo::next() const
    {
        const EffectInfo* n = this + 1;
        return n < Registry::table_ + Registry::offered_ ? n : nullptr;
    }

    void Registry::add(const EffectDesc& desc) noexcept
    {
        if (count_ >= kEffectCapacity)
        {
            overflow_ = true;
            return;
        }
        // Sorted insert, so the order does not depend on which object file the
        // linker happened to put first. A handful of comparisons per effect at
        // startup.
        EffectInfo e;
        e.desc_ = &desc;
        uint16_t i = count_;
        while (i > 0 && before(e, table_[i - 1]))
        {
            table_[i].desc_ = table_[i - 1].desc_;
            --i;
        }
        table_[i].desc_ = &desc;
        ++count_;
        if (e.category() != Category::System) ++offered_;
    }

    const EffectDesc* Registry::remove(uint32_t id) noexcept
    {
        for (uint16_t i = 0; i < count_; ++i)
        {
            if (table_[i].id() != id) continue;
            const EffectDesc* gone = table_[i].desc_;
            if (i < offered_) --offered_;
            for (--count_; i < count_; ++i) table_[i].desc_ = table_[i + 1].desc_;
            return gone;
        }
        return nullptr;
    }

    bool Registry::overflowed() { return overflow_; }

    const EffectInfo* Registry::head() { return offered_ > 0 ? &table_[0] : nullptr; }

    uint16_t Registry::count() { return offered_; }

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

    const EffectInfo* Registry::at(uint16_t index) { return index < offered_ ? &table_[index] : nullptr; }

    const EffectInfo* Registry::service(uint32_t id)
    {
        for (uint16_t i = offered_; i < count_; ++i)
            if (table_[i].id() == id) return &table_[i];
        return nullptr;
    }

    const EffectInfo* Registry::fallback()
    {
        return count_ > 0 ? &table_[0] : nullptr;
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
