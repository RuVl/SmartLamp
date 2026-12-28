#include "HttpServer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>

#include <ArduinoJson.h>

#include "app/Lamp.h"
#include "core/Env.h"
#include "core/Registry.h"

// Generated from src/sim/index.html by src/sim/page.py (pre-build script).
#include "page.h"

namespace
{
    // fetch() posts bare bodies ("Fire", "80", "speed=120"); strip any trailing
    // whitespace the transport may add so name lookups never miss on a '\n'.
    std::string trimmed(std::string s)
    {
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
        return s;
    }
}

bool HttpServer::begin(uint16_t port)
{
    listener_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listener_ < 0) return false;

    int yes = 1;
    setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (bind(listener_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
    {
        close();
        return false;
    }
    listen(listener_, 64);

    printf("http://localhost:%u - %u effects\n", port, core::Registry::count());
    fflush(stdout);
    return true;
}

void HttpServer::close()
{
    for (int fd : streams_) ::close(fd);
    streams_.clear();
    if (listener_ >= 0)
    {
        ::close(listener_);
        listener_ = -1;
    }
}

void HttpServer::reply(int fd, const char* status, const char* type, const std::string& body)
{
    const std::string head = std::string("HTTP/1.1 ") + status +
        "\r\nContent-Type: " + type +
        "; charset=utf-8\r\nContent-Length: " + std::to_string(body.size()) +
        "\r\nConnection: close\r\n\r\n";
    (void)!write(fd, head.data(), head.size());
    (void)!write(fd, body.data(), body.size());
}

std::string HttpServer::stateJson() const
{
    // On the host a core::Flash is a plain pointer, so ptr() is readable here
    // as it is; the lamp's own code goes through net::fs() instead.
    JsonDocument doc;
    JsonArray categories = doc["categories"].to<JsonArray>();
    for (uint8_t i = 0; i < core::kCategoryCount; ++i)
    {
        const core::Category c = core::Category(i);
        if (core::Registry::count(c) == 0) continue; // the panel never offers an empty one
        JsonObject o = categories.add<JsonObject>();
        o["name"] = core::categoryName(c).ptr();
        JsonArray effects = o["effects"].to<JsonArray>();
        for (const core::EffectInfo* e = core::Registry::first(c); e != nullptr && e->category() == c; e = e->next())
            effects.add(e->name().ptr());
    }

    app::Lamp& lamp = app::lamp();
    if (const core::EffectInfo* fx = lamp.effect())
    {
        doc["effect"] = fx->name().ptr();
        doc["category"] = core::categoryName(fx->category()).ptr();
    }
    doc["on"] = lamp.isOn();
    doc["dawn"] = lamp.dawn();
    doc["brightness"] = lamp.brightness();
    doc["sleep"] = lamp.sleepLeft();
    doc["limit"] = lamp.currentLimit();
    // The lamp's render() timing (app::Lamp::RenderCost), here in host
    // microseconds: an order of magnitude below the board's. For a device
    // estimate, tools/preview.py perf.
    const app::RenderCost cost = lamp.renderCost();
    doc["renderUs"] = cost.avgUs;
    doc["renderMaxUs"] = cost.maxUs;
    // The lamp-level text slot and the clock the effects see (core/Env.h).
    doc["text"] = lamp.text();
    const core::Clock& clock = core::env().clock;
    if (clock.valid)
    {
        char hms[16];
        snprintf(hms, sizeof(hms), "%02u:%02u:%02u", clock.hour, clock.minute, clock.second);
        doc["clock"] = hms;
    }

    JsonArray params = doc["params"].to<JsonArray>();
    lamp.forEachParam([&](core::Param& p)
    {
        JsonObject o = params.add<JsonObject>();
        o["key"] = p.key().ptr();
        o["id"] = p.key().ptr(); // the page addresses inputs by id
        o["label"] = p.label().ptr();
        o["min"] = p.min();
        o["max"] = p.max();
        // As MQTT reports it: RGB565, hi:lo, x:y unsigned for the packed kinds.
        o["value"] = p.wire();
        static const char* const kinds[] = {"slider", "hue", "switch", "select", "color",
                                            "range", "button", "joystick", "text"};
        o["kind"] = kinds[uint8_t(p.kind())];
        if (!p.options().empty()) o["options"] = p.options().ptr();
        if (p.kind() == core::Param::Kind::Joystick) o["spring"] = p.spring();
    });

    std::string out;
    serializeJson(doc, out);
    return out;
}

void HttpServer::handleRequest(int fd, const std::string& request)
{
    const size_t eol = request.find("\r\n");
    const std::string line = request.substr(0, eol);
    const size_t firstSp = line.find(' ');
    const size_t lastSp = line.rfind(' ');
    const bool post = line.rfind("POST ", 0) == 0;
    const std::string path =
        (firstSp == std::string::npos || lastSp == std::string::npos || lastSp <= firstSp)
        ? std::string()
        : line.substr(firstSp + 1, lastSp - firstSp - 1);
    const size_t bodyAt = request.find("\r\n\r\n");
    const std::string body =
        bodyAt == std::string::npos ? std::string() : trimmed(request.substr(bodyAt + 4));

    app::Lamp& lamp = app::lamp();

    if (path == "/")
    {
        reply(fd, "200 OK", "text/html", kPage);
    }
    else if (path == "/events")
    {
        static const char head[] =
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\n\r\n";
        (void)!write(fd, head, strlen(head));
        streams_.push_back(fd);
        return; // stays open for the SSE stream
    }
    else if (path == "/api/state")
    {
        reply(fd, "200 OK", "application/json", stateJson());
    }
    else if (post && path == "/api/effect")
    {
        if (!body.empty()) lamp.selectEffect(body.c_str());
        noContent(fd);
    }
    else if (post && path == "/api/category")
    {
        // By name, like the effect; the lamp picks the effect within it.
        if (!body.empty()) lamp.selectCategory(body.c_str());
        noContent(fd);
    }
    else if (post && path == "/api/power")
    {
        lamp.setPower(atoi(body.c_str()) != 0);
        noContent(fd);
    }
    else if (post && path == "/api/brightness")
    {
        const int v = atoi(body.c_str());
        lamp.setBrightness(uint8_t(v < 0 ? 0 : (v > 100 ? 100 : v)));
        noContent(fd);
    }
    else if (post && path == "/api/sleep")
    {
        const int v = atoi(body.c_str());
        lamp.sleep(uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v)));
        noContent(fd);
    }
    else if (post && path == "/api/quiet")
    {
        // "10 23:00 7:00": the limit in percent and the hours.
        core::QuietHours q;
        int percent = 0;
        char from[8] = "", to[8] = "";
        if (sscanf(body.c_str(), "%d %7s %7s", &percent, from, to) == 3 &&
            core::parseTime(from, q.from) && core::parseTime(to, q.to) && percent >= 0 && percent <= 100)
        {
            q.percent = uint8_t(percent);
            lamp.setQuietHours(q);
        }
        noContent(fd);
    }
    else if (post && path == "/api/alarm")
    {
        // "2 7:00 20 100": core::Alarm::Days, the time, minutes of dawn, brightness.
        core::Alarm a;
        int days = 0, dawn = 0, percent = 0;
        char at[8] = "";
        if (sscanf(body.c_str(), "%d %7s %d %d", &days, at, &dawn, &percent) == 4 && core::parseTime(at, a.at) &&
            days >= 0 && days <= 3 && dawn >= 1 && dawn <= 60 && percent >= 1 && percent <= 100)
        {
            a.days = core::Alarm::Days(days);
            a.dawn = uint8_t(dawn);
            a.percent = uint8_t(percent);
            lamp.setAlarm(a);
        }
        noContent(fd);
    }
    else if (post && path == "/api/limit")
    {
        // Milliamps; 0 switches the limiter off.
        const int v = atoi(body.c_str());
        lamp.setCurrentLimit(uint16_t(v < 0 ? 0 : (v > 65535 ? 65535 : v)));
        noContent(fd);
    }
    else if (post && path == "/api/param")
    {
        // "speed=70", "color=#ff8000", "glow=20..80", "wind=30,-50", "splash=1":
        // the same text MQTT sends, parsed by the Param itself.
        const size_t eq = body.find('=');
        if (eq != std::string::npos)
            lamp.setParam(body.substr(0, eq).c_str(), body.c_str() + eq + 1);
        noContent(fd);
    }
    else if (post && path == "/api/text")
    {
        // The raw UTF-8 body; the lamp cuts it to the slot on a character boundary.
        lamp.setText(body.c_str());
        noContent(fd);
    }
    else
    {
        reply(fd, "404 Not Found", "text/plain", "no");
    }
    ::close(fd);
}

void HttpServer::serve()
{
    if (listener_ < 0) return;
    // Everything queued, not one request per frame: a slider being dragged
    // posts faster than the lamp renders, and served one per loop the queue
    // grows and the picture trails the mouse by seconds.
    for (;;)
    {
        pollfd p{listener_, POLLIN, 0};
        if (poll(&p, 1, 0) <= 0) return;

        const int fd = accept(listener_, nullptr, nullptr);
        if (fd < 0) return;

        // The head and the body may arrive in separate segments; read until
        // Content-Length is satisfied (or the buffer is full).
        char buf[4096];
        size_t got = 0;
        size_t need = sizeof(buf) - 1;
        while (got < need)
        {
            const ssize_t n = read(fd, buf + got, sizeof(buf) - 1 - got);
            if (n <= 0) break;
            got += size_t(n);
            buf[got] = 0;
            const char* headEnd = strstr(buf, "\r\n\r\n");
            if (headEnd == nullptr) continue;
            const char* cl = strcasestr(buf, "Content-Length:");
            const size_t bodyLen = (cl != nullptr && cl < headEnd) ? size_t(atoi(cl + 15)) : 0;
            need = std::min(sizeof(buf) - 1, size_t(headEnd + 4 - buf) + bodyLen);
        }
        if (got == 0)
        {
            ::close(fd);
            continue;
        }
        buf[got] = 0;
        handleRequest(fd, std::string(buf, got));
    }
}

void HttpServer::broadcast()
{
    if (streams_.empty() || !grabber_) return;

    uint8_t rgb[kPixels * 3];
    grabber_(rgb);

    static const char* hex = "0123456789abcdef";
    std::string msg("data: ");
    msg.reserve(8 + kPixels * 6);
    for (uint8_t v : rgb)
    {
        msg += hex[v >> 4];
        msg += hex[v & 15];
    }
    msg += "\n\n";
    // The new effect exists only after the fade-out; the page must not read
    // its parameters before that. Same fix as the lamp's panel (WebUi.cpp).
    if (app::lamp().consumeActivated()) msg += "event: state\ndata: 1\n\n";

    for (size_t i = 0; i < streams_.size();)
    {
        if (write(streams_[i], msg.data(), msg.size()) < 0)
        {
            ::close(streams_[i]);
            streams_.erase(streams_.begin() + long(i));
        }
        else
        {
            ++i;
        }
    }
}
