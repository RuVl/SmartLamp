#include "Guide.h"

#include <string.h>

#include <FastLED.h>

#include "core/Draw.h"
#include "core/Env.h"
#include "core/Flash.h"
#include "core/Font.h"

namespace app
{
    namespace
    {
        // About one letter a second passes the front: these are letters to be
        // copied into a phone, not words that are recognised at a glance.
        constexpr uint16_t kPxPerS = 8;
        constexpr uint16_t kFadeMs = 500;
        constexpr uint8_t kRounds = 2; // Connected
        constexpr int8_t kTextTop = 9; // frame row of the font cell's top row
        // The joint at the back stays dark, or the end of the line would run
        // into its beginning (effects/RunningText.cpp).
        constexpr uint8_t kMargin = 1;
        constexpr uint8_t kIconX = 4; // centred on core::kFrontMid
        constexpr uint8_t kIconW = 7;
        constexpr uint8_t kIconH = 5;

        enum class Icon : uint8_t { Net, Lock, Tick };

        // Rows from the top, bit 6 = left column.
        const uint8_t kIcons[3][kIconH] CORE_PROGMEM = {
            {0b0111110, 0b1000001, 0b0011100, 0b0100010, 0b0001000},
            {0b0011100, 0b0100010, 0b0111110, 0b0110110, 0b0111110},
            {0b0000001, 0b0000010, 0b1000100, 0b0101000, 0b0010000},
        };

        struct Page
        {
            Icon icon;
            uint32_t color;
            core::Flash label; // dimmer than the value: it is not to be typed
            const char* value;
        };

        constexpr uint32_t kWarm = 0xFFA040;
        constexpr uint32_t kCool = 0x50B0FF;
        constexpr uint32_t kGood = 0x40E060;
        constexpr uint32_t kBad = 0xFF3010;

        void drawIcon(const core::Frame& f, Icon icon, CRGB c)
        {
            for (uint8_t r = 0; r < kIconH; ++r)
            {
                const uint8_t bits = CORE_READ_BYTE(&kIcons[uint8_t(icon)][r]);
                for (uint8_t x = 0; x < kIconW; ++x)
                    if (bits >> (kIconW - 1 - x) & 1) core::plot(f, kIconX + x, f.height() - 1 - r, c);
            }
        }

        // The network sign, large, its arcs lighting up one after another
        // from the dot outwards: "looking for it".
        void drawSearch(const core::Frame& f, uint32_t ms)
        {
            const auto arc = [&](uint8_t n)
            {
                // Each arc follows the one below it by a sixth of the cycle.
                const auto phase = uint8_t(ms * 256 / 2400 - n * 42);
                CRGB c(kWarm);
                return c.nscale8_video(uint8_t(24 + scale8(cubicwave8(phase), 231)));
            };
            const auto row = [&](uint8_t y, uint8_t x0, uint8_t x1, CRGB c)
            {
                for (uint8_t x = x0; x <= x1; ++x) core::plot(f, x, y, c);
            };
            const auto pair = [&](uint8_t y, uint8_t half, CRGB c)
            {
                core::plot(f, core::kFrontMid - half, y, c);
                core::plot(f, core::kFrontMid + half, y, c);
            };
            constexpr uint8_t m = core::kFrontMid;
            row(5, m, m, arc(0));
            row(8, m - 1, m + 1, arc(1));
            pair(7, 2, arc(1));
            row(10, m - 2, m + 2, arc(2));
            pair(9, 3, arc(2));
            pair(8, 4, arc(2));
        }

        // One line passing right to left, a whole LED at a time. Returns false
        // when it has left.
        bool drawLine(const core::Frame& f, const Page& p, uint32_t ms, uint8_t level)
        {
            char text[24 + 64];
            size_t n = p.label.copyTo(text, sizeof(text));
            const uint8_t labelled = core::textLength(text);
            if (p.value != nullptr)
            {
                text[n++] = ' ';
                core::copyUtf8(text + n, sizeof(text) - n, p.value);
            }

            CRGB value(p.color);
            CRGB label = value;
            label.nscale8_video(90);
            // With nothing after it the label is the message.
            if (p.value == nullptr) label = value;
            value.nscale8_video(level);
            label.nscale8_video(level);

            const core::Font& font = core::kFont6x10;
            int32_t x = f.width() - kMargin - int32_t(ms * kPxPerS / 1000);
            const char* s = text;
            uint8_t i = 0;
            for (uint32_t cp = core::utf8Next(s); cp != 0; cp = core::utf8Next(s), ++i)
            {
                const uint8_t g = core::glyphOf(cp);
                const uint8_t w = core::glyphWidth(font, g);
                for (uint8_t col = 0; col < w; ++col, ++x)
                {
                    if (x < kMargin || x >= f.width() - kMargin) continue;
                    const uint16_t bits = core::glyphColumn(font, g, col);
                    for (uint8_t r = 0; r < font.height; ++r)
                        if (bits >> r & 1) core::plot(f, x, kTextTop - r, i < labelled ? label : value);
                }
                ++x;
            }
            return x > kMargin;
        }
    }

    void Guide::begin(Scene scene)
    {
        scene_ = scene;
        page_ = 0;
        round_ = 0;
        leaving_ = false;
        fadeMs_ = 0;
        pageMs_ = 0;
        sceneMs_ = 0;
    }

    void Guide::show(Scene scene, const char* a, const char* b)
    {
        if (a != nullptr) core::copyUtf8(a_, sizeof(a_), a);
        if (b != nullptr) core::copyUtf8(b_, sizeof(b_), b);
        if (scene == Scene::Setup) haveSetup_ = true;
        // The addresses took the place of the network and the password.
        if (scene == Scene::Connected) haveSetup_ = false;
        begin(scene);
    }

    bool Guide::nextPage()
    {
        pageMs_ = 0;
        switch (scene_)
        {
        case Scene::Setup:
            // An open network has no password to show.
            page_ = b_[0] != 0 ? uint8_t(page_ ^ 1) : 0;
            return true;
        case Scene::Connected:
            page_ ^= 1;
            return page_ != 0 || ++round_ < kRounds;
        case Scene::Connecting: return true;
        default:
            if (!haveSetup_) return false;
            begin(Scene::Setup);
            return true;
        }
    }

    bool Guide::render(core::Frame& f, uint16_t dtMs)
    {
        f.clear();
        pageMs_ += dtMs;
        sceneMs_ += dtMs;
        fadeMs_ = uint16_t(fadeMs_ + dtMs > kFadeMs ? kFadeMs : fadeMs_ + dtMs);
        const uint8_t ramp = dim8_video(uint8_t(fadeMs_ * 255u / kFadeMs));
        if (leaving_ && fadeMs_ >= kFadeMs) return false;
        const uint8_t level = leaving_ ? uint8_t(255 - ramp) : ramp;

        if (scene_ == Scene::Connecting)
        {
            drawSearch(f, sceneMs_);
            for (uint16_t i = 0; i < f.count(); ++i) f[i].nscale8(level);
            return true;
        }

        Page p{Icon::Net, kWarm, FSTR("Сеть"), a_};
        switch (scene_)
        {
        case Scene::Setup:
            if (page_ != 0) p = {Icon::Lock, kCool, FSTR("Пароль"), b_};
            break;
        case Scene::Connected:
            if (page_ == 0) p = {Icon::Tick, kGood, FSTR("Готово!"), a_};
            else p = {Icon::Tick, kGood, FSTR("или"), b_};
            break;
        case Scene::BadPassword: p = {Icon::Lock, kBad, FSTR("Пароль WiFi не подошёл"), nullptr};
            break;
        case Scene::NotFound: p = {Icon::Net, kBad, FSTR("Сеть не найдена"), nullptr};
            break;
        default: p = {Icon::Net, kBad, FSTR("Роутер не ответил"), nullptr};
            break;
        }

        drawIcon(f, p.icon, CRGB(p.color).nscale8_video(level));
        if (!leaving_ && !drawLine(f, p, pageMs_, level) && !nextPage())
        {
            leaving_ = true;
            fadeMs_ = 0;
        }
        return true;
    }
}
