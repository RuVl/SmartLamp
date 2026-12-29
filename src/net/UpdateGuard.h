#pragma once
// The last look at a new firmware before the bootloader may copy it.
//
// Installed into the core's Update once, so it covers every way in: the panel's
// upload, ArduinoOTA and the lamp updating itself. Update.end() reads the whole
// staged image back from flash through it, and fails unless it is good.

#include <WString.h>

namespace net::update_guard
{
    void begin();

    // Why Update.end() refused the last image, for the owner; nullptr if it was
    // not this check that did.
    const __FlashStringHelper* refused();
}
