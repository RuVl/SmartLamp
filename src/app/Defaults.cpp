// A default reaches the database the first time an effect is opened, because
// the panel binds its widgets to existing keys. So when a later firmware ships
// a better default, a lamp that has ever shown the effect keeps the old one,
// and nobody can tell that from a choice.
//
// Here a saved value that still equals the old default moves to the new one. A
// value the owner has set stays - unless it happens to be the old default,
// which costs one touch of a slider.
//
// When retuning a default: raise kSet, add a row with that number.

#include "app/Defaults.h"

#include <stdint.h>

#include "app/Keys.h"
#include "core/Flash.h"
#include "core/Param.h"
#include "hal/Storage.h"

namespace app
{
    namespace
    {
        constexpr int32_t kSet = 3;

        struct Change
        {
            uint32_t key; // hal::paramKey: hash of "<effect>.<param>"
            int16_t was, now;
            uint8_t set; // applied to lamps last brought up to an older one
        };

        constexpr int16_t rgb(uint32_t c) { return int16_t(core::toRgb565(c)); }

        constexpr Change kChanges[] = {
            {core::fnv1a("Лавовая лампа.liquid"), rgb(0x300018), rgb(0x2C0014), 1},
            {core::fnv1a("Смена цвета.color2"), rgb(0x2040FF), rgb(0xFF1800), 1},
            {core::fnv1a("Костёр.sparks"), 40, 30, 1},
            {core::fnv1a("Свеча.draft"), 35, 30, 1},
            {core::fnv1a("Аквариум.kind"), 3, 1, 1},
            {core::fnv1a("Снегопад.speed"), 50, 45, 1},
            {core::fnv1a("Снегопад.density"), 30, 50, 1},
            {core::fnv1a("Снегопад.drifts"), 0, 1, 1},
            {core::fnv1a("Фейерверк.city"), 0, 1, 1},
            {core::fnv1a("Светлячки.trace"), 0, 1, 1},
            {core::fnv1a("Шум 3D.speed"), 30, 40, 1},
            {core::fnv1a("Часы.layout"), 0, 1, 1},
            {core::fnv1a("Часы.layout"), 3, 1, 2}, // «Двоичные», removed
            {core::fnv1a("Часы.ring"), rgb(0x2080FF), rgb(0xED333B), 3},
            {core::fnv1a("Витраж.mode"), 0, 2, 3},
            {core::fnv1a("Гирлянда.mood"), 2, 1, 3}, // «Бегущая волна», removed
        };

        void move(uint32_t key, int16_t was, int16_t now)
        {
            hal::Storage& db = hal::storage();
            // Two different fallbacks tell "not saved" from any saved value.
            if (int16_t(db.getInt(key, was)) != was || int16_t(db.getInt(key, now)) != was) return;
            db.setInt(key, now);
        }

        // One call a row with constant arguments: a table read at run time
        // would sit in RAM.
        template <unsigned N>
        void moveAll(int32_t have)
        {
            if constexpr (N > 0)
            {
                moveAll<N - 1>(have);
                constexpr Change c = kChanges[N - 1];
                if (have < c.set) move(c.key, c.was, c.now);
            }
        }
    }

    void refreshDefaults()
    {
        const int32_t have = hal::storage().getInt(keys::kDefaults, 0);
        if (have >= kSet) return;
        moveAll<sizeof(kChanges) / sizeof(kChanges[0])>(have);
        hal::storage().setInt(keys::kDefaults, kSet);
    }
}
