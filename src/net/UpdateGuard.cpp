#include "UpdateGuard.h"

#include <Arduino.h>
#include <Updater.h>

#include "ImageCheck.h"

namespace net::update_guard
{
    namespace
    {
        ImageCheck::Verdict g_verdict = ImageCheck::Verdict::Good;

        // Update's place for a signature check, used without a signature: with
        // length() 0 it still reads everything it staged and asks for a verdict.
        // While it is taken Update skips its MD5, which ArduinoOTA relies on;
        // the image's own CRC says the same.
        class Check final : public UpdaterHashClass, public UpdaterVerifyClass
        {
        public:
            void begin() override { check_ = ImageCheck(); }
            void add(const void* data, uint32_t len) override { check_.add(static_cast<const uint8_t*>(data), len); }
            void end() override { g_verdict = check_.verdict(); }
            int len() override { return 0; }
            const void* hash() override { return nullptr; }
            const unsigned char* oid() override { return nullptr; }

            uint32_t length() override { return 0; }
            bool verify(UpdaterHashClass*, const void*, uint32_t) override
            {
                return g_verdict == ImageCheck::Verdict::Good;
            }

        private:
            ImageCheck check_;
        };
        Check g_check;
    }

    void begin() { Update.installSignature(&g_check, &g_check); }

    const __FlashStringHelper* refused()
    {
        if (Update.getError() != UPDATE_ERROR_SIGN) return nullptr;
        switch (g_verdict)
        {
        case ImageCheck::Verdict::Good: break;
        case ImageCheck::Verdict::NotFirmware: return F("это не файл прошивки (нужен .bin, не архив)");
        case ImageCheck::Verdict::Broken: return F("файл прошивки повреждён или скачан не целиком");
        case ImageCheck::Verdict::Foreign: return F("это прошивка другого устройства, не лампы");
        }
        return nullptr;
    }
}
