#pragma once

#include <stdint.h>

namespace net::web
{
    void begin();
    void tick();

    // The panel's password has been changed in the database.
    void applyPassword();

    // Appends new log lines to open panels, at most once a second. Returns false
    // when throttled, so the caller keeps its dirty flag.
    bool pushLog();

    // A panel asked for something in the last few seconds.
    bool focused();

    // millis() of the last message sent with the panel's password, 0 if none.
    uint32_t usedMs();

    // Has an open panel build itself anew, soon.
    void refresh();

    // Closes the panel and its port to make room in the heap, and opens it
    // again (SelfUpdate.cpp).
    void suspend();
    void resume();
}
