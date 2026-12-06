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
// What an effect costs in RAM is one 8-byte list node. Its name, category,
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
        Light,      // Свет: solid colour, white, rainbow, night lights
        Flame,      // Пламя: fire, bonfire, candle, incense
        Water,      // Вода: ocean, ripples, rain, aquarium, liquids
        Sky,        // Небо: snow, storm, aurora, landscapes, sunrise
        Space,      // Космос: stars, galaxies, planets, comets
        Patterns,   // Узоры: noise, plasma, waves, kaleidoscopes, glass
        Geometry,   // Геометрия: polar shapes, tunnels, spirals, figures
        Particles,  // Частицы: fireworks, confetti, flocks, sparks
        Simulation, // Симуляции: cellular automata, sand, mazes, physics
        Text,       // Текст и время: running text, clocks, timers
        System,     // Система: diagnostics, test patterns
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

    // A volatile 32-bit load: GCC must not narrow it to a byte or half-word
    // load (it may for a plain one), which would fault on flash.
    template <typename T>
    T flashRead(const T& field)
    {
        // A pointer is 8 bytes on the host; on the board both are 4.
        static_assert(sizeof(T) == sizeof(uint32_t) || sizeof(T) == sizeof(void*),
                      "flash is read in aligned 32-bit words");
        return *static_cast<const volatile T*>(&field);
    }

    // A registry entry: the RAM list node pointing at the flash descriptor.
    class EffectInfo
    {
    public:
        // Links itself into the registry. Only REGISTER_EFFECT makes these.
        explicit EffectInfo(const EffectDesc& desc) noexcept;

        EffectInfo(const EffectInfo&) = delete;
        EffectInfo& operator=(const EffectInfo&) = delete;

        [[nodiscard]] Flash name() const { return Flash(flashRead(desc_->name)); }
        [[nodiscard]] uint32_t id() const { return flashRead(desc_->id); }
        [[nodiscard]] Category category() const { return Category(flashRead(desc_->category)); }
        [[nodiscard]] uint16_t size() const { return uint16_t(flashRead(desc_->size)); }
        Effect* construct(void* storage) const { return flashRead(desc_->construct)(storage); }

        [[nodiscard]] const EffectInfo* next() const { return next_; }

    private:
        const EffectDesc* desc_;
        EffectInfo* next_ = nullptr;

        friend class Registry;
    };

    class Registry
    {
    public:
        static void add(EffectInfo& info) noexcept;

        // In catalogue order: by category, then by name.
        static const EffectInfo* head();

        static uint16_t count();

        // By display name, as MQTT and the simulator send it. nullptr if none.
        static const EffectInfo* find(const char* name);

        // By stable id - what the lamp persists. nullptr if none.
        static const EffectInfo* byId(uint32_t id);

        // Position in the whole catalogue; nullptr past the end.
        static const EffectInfo* at(uint16_t index);

        // What to show when nothing (valid) was chosen: the first effect that
        // is not a diagnostic.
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
    };
}

// Registers an effect: type, display name (Russian, shown in the panel and
// used as the MQTT name) and a core::Category enumerator, unqualified:
//
//     REGISTER_EFFECT(Fire, "Огонь", Nature)
//
// The name and the descriptor go to flash; only the 8-byte list node is in RAM.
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
    static ::core::EffectInfo info_##Type{desc_##Type};
