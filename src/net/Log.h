#pragma once
// One log for the whole network layer, shown in the web panel and on Serial.

#include <Arduino.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include <core/logger.h>
#pragma GCC diagnostic pop

namespace net
{
    // Everything, in order - the panel's page "Для мастера". The owner has the
    // last reason next to the WiFi and MQTT settings instead (status()).
    sets::Logger& log();

    // Appends a line with the level prefix the panel colours by.
    void logInfo(const String& s);

    void logWarn(const String& s);

    void logError(const String& s);

    // Microseconds as milliseconds with one decimal and a comma, "1,8": how
    // the log and the panel print the render cost.
    String msText(uint32_t us);
}
