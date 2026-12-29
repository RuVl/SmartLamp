#pragma once
// Which web requests come from the lamp's own pages. The panel trusts whoever
// reaches it on the home network, but the browser there also runs other
// people's sites, and those can send requests to the lamp as well:
//
//  - a page posts to http://192.168.x.x/... or opens its WebSocket. The browser
//    says who asks in Origin, and that is not the lamp;
//  - a site points its own name at the lamp's address after it has loaded (DNS
//    rebinding). It then is "same origin", but the name in Host is the site's;
//  - Settings takes changes over plain GET too, where there is no Origin.
//    Only the lamp's own page sends a Referer with the lamp's name in it.
//
// A request with none of these headers is not a browser's: curl, tools/.
// The rules are here, without Arduino, for the host tests (test/test_webguard);
// SettingsWs.h applies them.

#include <string.h>
#include <strings.h>

namespace net::guard
{
    // Length of the host part, without the port.
    inline size_t hostLength(const char* host)
    {
        return strcspn(host, ":/");
    }

    // May a page at this Host be the lamp's? An address in digits cannot be
    // rebound, and nobody on the internet owns a name without a dot or in the
    // zones home routers use.
    inline bool homeHost(const char* host)
    {
        size_t n = hostLength(host);
        if (n != 0 && host[n - 1] == '.') --n;
        if (n == 0) return false;

        bool digits = true, dot = false;
        for (size_t i = 0; i < n; ++i)
        {
            if (host[i] == '.') dot = true;
            else if (host[i] < '0' || host[i] > '9') digits = false;
        }
        if (digits || !dot) return true;

        static const char zones[][12] = {".local", ".lan", ".home", ".home.arpa", ".internal"};
        for (const char* zone : zones)
        {
            const size_t z = strlen(zone);
            if (n > z && strncasecmp(host + n - z, zone, z) == 0) return true;
        }
        return false;
    }

    // Is `url` (an Origin or a Referer) on this Host, port included? "null",
    // which a sandboxed frame or a file sends, is not.
    inline bool sameSite(const char* url, const char* host)
    {
        const char* at = strstr(url, "://");
        if (at == nullptr) return false;
        at += 3;
        const size_t n = strcspn(at, "/?#");
        return n == strlen(host) && strncasecmp(at, host, n) == 0;
    }
}
