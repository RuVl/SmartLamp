#pragma once
// The catalogue of effects.
//
// Effects register themselves: REGISTER_EFFECT at the bottom of an effect's
// .cpp links it into the list before main() runs. There is no enum to extend,
// no name string to keep in sync and no switch to edit - adding an effect
// touches exactly one file.
//
// Construction uses placement new into a static arena, so switching effects
// never touches the heap. An effect too large for the arena fails to compile
// instead of failing in the field.
//
// What an effect costs in RAM is one 4-byte table slot. Its name, category,
// size and constructor are a descriptor in flash (CORE_PROGMEM), and its
// parameters exist only while it is the active effect - so the catalogue can
// grow by dozens of effects without taking heap from the network stack.
//
// The list is kept sorted by category, then by name: that is the order of the
// panel, of the simulator and of "next effect". Registration order (link
// order) means nothing, which is why the lamp persists an effect by id(), never
// by position.

#include <stdint.h>

#include <new>

#include "Effect.h"
#include "Flash.h"

namespace core
{
    // What the owner picks from first. Declaration order is display order.
    //
    // Narrow on purpose: the panel page and the Home Assistant light config
    // carry the effect names of one category, so a category of ~8 effects
    // keeps both small (docs/memory.md). Split a category before it grows
    // past ~12.
    enum class Category : uint8_t
    {
        Light,      // Свет: white, one colour, night lights, the lava lamp
        Flame,      // Пламя: fire, bonfire, candle
        Water,      // Вода: ocean, rain, aquarium
        Sky,        // Небо: snow, aurora, sunrise, the seasons
        Scenes,     // Сцены: places and stories to look into
        Blends,     // Переливы: colour flowing - noise, stained glass
        Simulation, // Симуляции: life, sand
        Text,       // Текст и время: running text, clocks, timers
        System,     // Система: diagnostics. Never offered: see Registry::service()
    };

    constexpr uint8_t kCategoryCount = uint8_t(Category::System) + 1;

    // Russian display name, in flash.
    Flash categoryName(Category c);

    // The constant half of a registry entry, emitted by REGISTER_EFFECT into
    // flash. Every field is 32 bits wide on the board, because flash only
    // takes aligned 32-bit loads; read them through flashRead().
    struct EffectDesc
    {
        const char* name;                   // flash
        uint32_t id;                        // fnv1a(name), stable across builds
        Effect* (*construct)(void* storage);
        uint32_t category;                  // a Category
        uint32_t size;                      // sizeof the effect, for the arena
    };

    // A registry entry: one slot of the registry's sorted table, pointing at
    // the flash descriptor. The table is filled by REGISTER_EFFECT before
    // main() and never changes after, so a pointer to an entry stays valid.
    class EffectInfo
    {
    public:
        EffectInfo(const EffectInfo&) = delete;
        EffectInfo& operator=(const EffectInfo&) = delete;

        [[nodiscard]] Flash name() const { return Flash(flashRead(desc_->name)); }
        [[nodiscard]] uint32_t id() const { return flashRead(desc_->id); }
        [[nodiscard]] Category category() const { return Category(flashRead(desc_->category)); }
        [[nodiscard]] uint16_t size() const { return uint16_t(flashRead(desc_->size)); }
        // Tells where the effect came from: src/modules has its own.
        [[nodiscard]] const EffectDesc& desc() const { return *desc_; }
        Effect* construct(void* storage) const { return flashRead(desc_->construct)(storage); }

        // The following entry in catalogue order; nullptr after the last one
        // the owner may pick.
        [[nodiscard]] const EffectInfo* next() const;

    private:
        constexpr EffectInfo() = default;

        const EffectDesc* desc_ = nullptr;

        friend class Registry;
    };

    // How many effects the table holds. A fixed table of 4-byte slots instead
    // of an 8-byte list node in every effect: with ~75 effects that is ~250 B
    // more heap. tools/memory_budget.py fails the build when the catalogue
    // outgrows it - raise it then.
#ifndef EFFECT_CAPACITY
#define EFFECT_CAPACITY 96
#endif
    constexpr uint16_t kEffectCapacity = EFFECT_CAPACITY;

    // What the owner picks from: everything below is about that catalogue.
    // Category::System is not part of it. Its effects are the firmware's own
    // tools, so no list, no count, no name lookup and no "next effect" ever
    // shows one; service() is the only way to them.
    class Registry
    {
    public:
        // Sorted insert of one descriptor. Only REGISTER_EFFECT calls it.
        static void add(const EffectDesc& desc) noexcept;

        // Takes an effect out again and returns its descriptor, nullptr if
        // there is none. For the simulator, which has every effect compiled in
        // and shows the store's only while they are installed. Moves the
        // entries after it: only before anything holds a pointer to one.
        static const EffectDesc* remove(uint32_t id) noexcept;

        // True if an effect did not fit into kEffectCapacity (it is then
        // missing from the catalogue; the host tests check this).
        static bool overflowed();

        // In catalogue order: by category, then by name.
        static const EffectInfo* head();

        static uint16_t count();

        // By display name, as MQTT and the simulator send it. nullptr if none.
        static const EffectInfo* find(const char* name);

        // By stable id - what the lamp persists. nullptr if none.
        static const EffectInfo* byId(uint32_t id);

        // Position in the whole catalogue; nullptr past the end.
        static const EffectInfo* at(uint16_t index);

        // An effect of Category::System, by id. nullptr if there is none.
        static const EffectInfo* service(uint32_t id);

        // What to show when nothing (valid) was chosen: the first effect. A
        // diagnostic only in a firmware that has nothing else.
        static const EffectInfo* fallback();

        // Neighbours in catalogue order, wrapping at both ends.
        static const EffectInfo* next(const EffectInfo* info);
        static const EffectInfo* prev(const EffectInfo* info);

        // --- by category; an empty category is skipped by every UI ---
        static uint16_t count(Category c);

        static const EffectInfo* first(Category c);

        // The n-th effect of a category; nullptr past its end.
        static const EffectInfo* at(Category c, uint16_t n);

        // Position of an effect within its own category.
        static uint16_t indexInCategory(const EffectInfo* info);

        // Category by its display name. False if there is no such category.
        static bool categoryByName(const char* name, Category& out);

    private:
        static EffectInfo table_[kEffectCapacity];
        static uint16_t count_;
        static uint16_t offered_; // without Category::System, which sorts last
        static bool overflow_;

        friend class EffectInfo;
    };
}

// Registers an effect: type, display name (Russian, shown in the panel and
// used as the MQTT name) and a core::Category enumerator, unqualified:
//
//     REGISTER_EFFECT(Fire, "Огонь", Flame)
//
// The name and the descriptor go to flash; RAM holds one 4-byte table slot.
// The descriptor is constexpr, so it is laid down by the compiler and nothing
// ever writes to it at run time (a write to flash would fault).
#define REGISTER_EFFECT(Type, DisplayName, CategoryName)                         \
    static_assert(sizeof(Type) <= EFFECT_ARENA_SIZE,                             \
                  #Type " does not fit into EFFECT_ARENA_SIZE");                 \
    static ::core::Effect* construct_##Type(void* storage) {                     \
        return new (storage) Type();                                             \
    }                                                                            \
    static const char name_##Type[] CORE_PROGMEM = DisplayName;                  \
    static constexpr ::core::EffectDesc desc_##Type CORE_PROGMEM = {             \
        name_##Type, ::core::fnv1a(DisplayName), &construct_##Type,              \
        uint32_t(::core::Category::CategoryName), uint32_t(sizeof(Type))};       \
    __attribute__((constructor)) static void register_##Type() {                 \
        ::core::Registry::add(desc_##Type);                                      \
    }
