#include "HttpServer.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>

#include <ArduinoJson.h>

#include "app/Lamp.h"
#include "core/Env.h"
#include "core/Registry.h"
#include "sim/hal/SimTouch.h"
#include "sim/ModuleStore.h"

// Generated from src/sim/index.html by src/sim/page.py (pre-build script).
#include "page.h"

namespace
{
    // Nothing the page or a store client sends is near this.
    constexpr size_t kMaxRequest = 64 * 1024;

    // The value of a query key, empty if it is not there. The module
    // API only passes numbers, so nothing is percent-decoded.
    std::string param(const std::string& query, const std::string& key)
    {
        for (size_t at = 0; at < query.size();)
        {
            const size_t end = std::min(query.find('&', at), query.size());
            if (query.compare(at, key.size() + 1, key + "=") == 0) return query.substr(at + key.size() + 1, end - at - key.size() - 1);
            at = end + 1;
        }
        return {};
    }

    uint32_t number(const std::string& query, const std::string& key)
    {
        return uint32_t(strtoul(param(query, key).c_str(), nullptr, 10));
    }

    // The hash the panel authenticates with (StringUtils).
    uint32_t panelHash(const std::string& password)
    {
        uint32_t h = 0;
        for (char c : password) h = h * 33 + uint8_t(c);
        return h;
    }

    // Gathers partial writes; the sockets do not block.
    bool writeAll(int fd, const std::string& data)
    {
        for (size_t at = 0; at < data.size();)
        {
            const ssize_t n = write(fd, data.data() + at, data.size() - at);
            if (n > 0) at += size_t(n);
            else
            {
                pollfd p{fd, POLLOUT, 0};
                if (n == 0 || errno != EAGAIN || poll(&p, 1, 1000) <= 0) return false;
            }
        }
        return true;
    }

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
    // Close-on-exec: a simulated restart replaces the process (main.cpp).
    listener_ = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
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
    for (const Connection& c : waiting_) ::close(c.fd);
    waiting_.clear();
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
    writeAll(fd, head + body);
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
    doc["favourite"] = lamp.effect() != nullptr && lamp.favourites().has(lamp.effect()->id());
    doc["carousel"] = lamp.carousel();
    doc["shuffle"] = lamp.shuffle();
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

void HttpServer::setModules(sim::ModuleStore* store, const std::string& password)
{
    modules_ = store;
    passwordHash_ = panelHash(password);
}

// The routes and answers of src/net/ModuleRoutes.h.
bool HttpServer::handleModules(int fd, const Request& r)
{
    if (modules_ == nullptr || (r.path != "/module" && r.path.rfind("/module/", 0) != 0)) return false;
    if (passwordHash_ != 0 && strtoul(param(r.query, "auth").c_str(), nullptr, 16) != passwordHash_)
    {
        reply(fd, "401 Unauthorized", "text/plain", "");
        return true;
    }
    const bool more = number(r.query, "more") != 0;
    if (r.path == "/module" && !r.post)
    {
        reply(fd, "200 OK", "application/json", modules_->stateJson());
        return true;
    }
    if (!r.post)
    {
        reply(fd, "404 Not Found", "text/plain", "");
        return true;
    }
    if (r.path == "/module")
    {
        const uint32_t at = number(r.query, "at");
        if (at != 0 && drop_ != Drop::Never)
        {
            if (drop_ == Drop::Once) drop_ = Drop::Never;
            modules_->brokenOff();
            return true; // closed without a word
        }
        const bool taken = modules_->feed(at, r.body, more);
        reply(fd, taken ? "202 Accepted" : "409 Conflict", "text/plain", "");
        return true;
    }
    bool taken = true;
    if (r.path == "/module/remove") taken = modules_->requestRemove(number(r.query, "id"), more);
    else if (r.path == "/module/enable") taken = modules_->requestEnable(number(r.query, "id"));
    else if (r.path == "/module/restart") taken = modules_->requestRestart();
    else if (r.path == "/module/dev") modules_->setDeveloper(number(r.query, "on") != 0);
    else
    {
        reply(fd, "404 Not Found", "text/plain", "");
        return true;
    }
    reply(fd, taken ? "202 Accepted" : "409 Conflict", "text/plain", "");
    return true;
}

HttpServer::Request HttpServer::parse(const std::string& in)
{
    Request r;
    const std::string line = in.substr(0, in.find("\r\n"));
    const size_t firstSp = line.find(' ');
    const size_t lastSp = line.rfind(' ');
    r.post = line.rfind("POST ", 0) == 0;
    if (firstSp != std::string::npos && lastSp > firstSp) r.path = line.substr(firstSp + 1, lastSp - firstSp - 1);
    const size_t q = r.path.find('?');
    if (q != std::string::npos)
    {
        r.query = r.path.substr(q + 1);
        r.path.resize(q);
    }
    r.body = in.substr(in.find("\r\n\r\n") + 4);
    return r;
}

void HttpServer::handleRequest(int fd, const Request& r)
{
    const bool post = r.post;
    const std::string& path = r.path;
    const std::string body = trimmed(r.body);

    app::Lamp& lamp = app::lamp();

    if (handleModules(fd, r))
    {
    }
    else if (path == "/")
    {
        reply(fd, "200 OK", "text/html", kPage);
    }
    else if (path == "/store" && sizeof(kStorePage) > 1)
    {
        // As the lamp serves it, the storefront's address filled in.
        std::string page = kStorePage;
        static const std::string kMark = "__STORE_URL__";
        for (size_t at = 0; (at = page.find(kMark, at)) != std::string::npos;) page.replace(at, kMark.size(), storeUrl_);
        reply(fd, "200 OK", "text/html", page);
    }
    else if (path == "/events")
    {
        static const char head[] =
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\n\r\n";
        writeAll(fd, head);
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
    else if (post && (path == "/api/favourite" || path == "/api/carousel" || path == "/api/shuffle"))
    {
        // As MQTT's cmd/favourite, cmd/carousel (minutes) and cmd/shuffle.
        const int v = atoi(body.c_str());
        if (path == "/api/favourite") lamp.setFavourite(v != 0);
        else if (path == "/api/carousel") lamp.setCarousel(v);
        else lamp.setShuffle(v != 0);
        noContent(fd);
    }
    else if (post && path == "/api/touch")
    {
        // The number of taps: the pad's gestures without the pad.
        const int taps = atoi(body.c_str());
        if (taps >= 1 && taps <= 3)
            hal::simTouch(taps == 1 ? hal::Gesture::Click : taps == 2 ? hal::Gesture::DoubleClick : hal::Gesture::TripleClick);
        noContent(fd);
    }
    else if (post && path == "/api/check")
    {
        lamp.checkMatrix();
        noContent(fd);
    }
    else if (post && path == "/api/guide")
    {
        // The pictures of the first start: "setup lamp-a4f2 k7mtax3w",
        // "connected lamp-a4f2.local 192.168.1.50", "connecting", "password",
        // "notfound", "noanswer", "off".
        static const char* const scenes[] = {"setup", "connecting", "connected", "password", "notfound", "noanswer"};
        const size_t s1 = body.find(' ');
        const size_t s2 = s1 == std::string::npos ? s1 : body.find(' ', s1 + 1);
        const std::string scene = body.substr(0, s1);
        const std::string a = s1 == std::string::npos ? "" : body.substr(s1 + 1, s2 == std::string::npos ? s2 : s2 - s1 - 1);
        const std::string b = s2 == std::string::npos ? "" : body.substr(s2 + 1);
        if (scene == "off") lamp.endGuide();
        for (uint8_t i = 0; i < 6; ++i)
            if (scene == scenes[i])
                lamp.guide(app::Scene(i), s1 == std::string::npos ? nullptr : a.c_str(),
                           s2 == std::string::npos ? nullptr : b.c_str());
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

// The length of the whole request once its head is here, 0 before that.
size_t HttpServer::expectedLength(const std::string& in)
{
    const size_t headEnd = in.find("\r\n\r\n");
    if (headEnd == std::string::npos) return 0;
    const std::string head = in.substr(0, headEnd);
    const char* cl = strcasestr(head.c_str(), "\r\nContent-Length:");
    return headEnd + 4 + (cl != nullptr ? strtoul(cl + 17, nullptr, 10) : 0);
}

bool HttpServer::serveConnection(Connection& c)
{
    char buf[4096];
    for (;;)
    {
        const ssize_t n = read(c.fd, buf, sizeof(buf));
        if (n > 0) c.in.append(buf, size_t(n));
        const size_t need = expectedLength(c.in);
        if (need != 0 && c.in.size() >= need)
        {
            c.in.resize(need);
            handleRequest(c.fd, parse(c.in));
            return true;
        }
        if (n < 0 && errno == EAGAIN) return false;
        if (n > 0 && c.in.size() <= kMaxRequest) continue;

        // Gone before the end. The lamp has the start of a piece by now.
        if (need != 0 && modules_ != nullptr)
        {
            const Request r = parse(c.in);
            const bool allowed = passwordHash_ == 0 || strtoul(param(r.query, "auth").c_str(), nullptr, 16) == passwordHash_;
            if (r.post && r.path == "/module" && allowed) modules_->brokenOff();
        }
        ::close(c.fd);
        return true;
    }
}

void HttpServer::serve()
{
    if (listener_ < 0) return;
    // Everything queued, not one request per frame: a slider being dragged
    // posts faster than the lamp renders, and served one per loop the queue
    // grows and the picture trails the mouse by seconds.
    for (;;)
    {
        const int fd = accept4(listener_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) break;
        waiting_.push_back({fd, {}});
    }
    for (size_t i = 0; i < waiting_.size();)
    {
        if (serveConnection(waiting_[i])) waiting_.erase(waiting_.begin() + long(i));
        else ++i;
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
        // A browser that does not keep up loses the stream and opens another:
        // half a frame would garble everything after it.
        if (write(streams_[i], msg.data(), msg.size()) != ssize_t(msg.size()))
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
