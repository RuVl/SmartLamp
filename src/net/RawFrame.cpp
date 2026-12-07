#include "RawFrame.h"

#include <Arduino.h>
#include <WiFiUdp.h>
#include <string.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include <StringUtils.h>
#pragma GCC diagnostic pop

#include "Config.h"
#include "Log.h"
#include "app/Lamp.h"
#include "hal/Database.h"

namespace net::rawframe
{
    namespace
    {
        constexpr size_t kHeader = 8;
        constexpr size_t kRow = MATRIX_WIDTH * 3;
        constexpr size_t kPayload = kRow * MATRIX_HEIGHT;

        // Polled from loop(), not a sys-context callback: the frame is the render
        // buffer, and only loop() may write it.
        WiFiUDP udp;

        uint32_t expectedAuth()
        {
            const String pass = hal::database().get(kPanelPass).toString();
            return pass.isEmpty() ? 0 : uint32_t(su::Text(pass).hash());
        }
    }

    void begin()
    {
        // Bound to any address, so it survives the station reconnecting.
        udp.begin(kPort);
    }

    void tick(uint32_t nowMs)
    {
        const int size = udp.parsePacket();
        if (size <= 0) return;

        uint8_t head[kHeader];
        if (size_t(size) < kHeader || udp.read(head, kHeader) != int(kHeader) || memcmp(head, "SLRF", 4) != 0)
        {
            udp.flush();
            return;
        }
        uint32_t auth = 0;
        memcpy(&auth, head + 4, sizeof(auth));
        const uint32_t want = expectedAuth();
        if (want != 0 && auth != want)
        {
            udp.flush();
            return;
        }

        app::Lamp& lamp = app::lamp();
        if (size_t(size) == kHeader)
        {
            if (lamp.overriding()) logInfo(F("Калибровка: кадр возвращён эффекту"));
            lamp.endOverride();
            return;
        }
        // One more byte after the pixels: a brightness in percent, for a frame
        // to be shown the way an effect's is (see Lamp::overrideFrame).
        if (size_t(size) != kHeader + kPayload && size_t(size) != kHeader + kPayload + 1)
        {
            udp.flush();
            return;
        }

        if (!lamp.overriding()) logInfo(F("Калибровка: кадр с ноутбука"));
        const core::Frame f = lamp.overrideFrame(nowMs);
        uint8_t row[kRow];
        for (uint8_t y = 0; y < MATRIX_HEIGHT; ++y)
        {
            if (udp.read(row, kRow) != int(kRow)) return; // size was checked; cannot happen
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                f.at(x, y) = CRGB(row[x * 3], row[x * 3 + 1], row[x * 3 + 2]);
        }
        uint8_t percent = 0;
        if (size_t(size) == kHeader + kPayload + 1 && udp.read(&percent, 1) == 1)
            lamp.overrideBrightness(percent > 100 ? 100 : percent);
    }
}
