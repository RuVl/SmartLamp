#include "Config.h"

#include <ESP8266WiFi.h>

#include "core/Env.h"
#include "core/Slug.h"
#include "hal/Database.h"

namespace net
{
    namespace
    {
        String g_lampName;
        String g_lampAddress;
        String g_pairAddress;

        String defaultName()
        {
            uint8_t mac[6];
            WiFi.macAddress(mac);
            char buf[16];
            snprintf(buf, sizeof(buf), "lamp-%02x%02x", mac[4], mac[5]);
            return String(buf);
        }
    }

    void refreshNames()
    {
        GyverDBFile& db = hal::database();
        db.init(kLampName, "");
        db.init(kPairName, "");
        char buf[kNameMax + 1];
        core::copyUtf8(buf, sizeof(buf), hal::dbString(kLampName).c_str());
        g_lampName = buf[0] != 0 ? String(buf) : defaultName();
        static_assert(sizeof(buf) > core::kAddressMax);
        core::slug(buf, sizeof(buf), g_lampName.c_str());
        g_lampAddress = buf[0] != 0 ? String(buf) : defaultName();
        core::slug(buf, sizeof(buf), hal::dbString(kPairName).c_str());
        g_pairAddress = buf;
    }

    const String& lampName()
    {
        if (g_lampName.isEmpty()) refreshNames();
        return g_lampName;
    }

    const String& lampAddress()
    {
        if (g_lampName.isEmpty()) refreshNames();
        return g_lampAddress;
    }

    const String& pairAddress()
    {
        if (g_lampName.isEmpty()) refreshNames();
        return g_pairAddress;
    }

    String topicOf(const String& address, const char* suffix)
    {
        String t;
        t.reserve(6 + address.length() + strlen(suffix));
        t += F("lamp/");
        t += address;
        t += '/';
        t += suffix;
        return t;
    }
}
