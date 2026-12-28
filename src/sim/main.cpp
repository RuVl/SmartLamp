#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include "app/Lamp.h"
#include "hal/Storage.h"
#include "modules/Keys.h"
#include "sim/hal/SimFrame.h"
#include "sim/hal/SimStorage.h"

#include "HttpServer.h"
#include "ModuleStore.h"

namespace fs = std::filesystem;

namespace
{
    constexpr int kFrameMs = 1000 / 60;
    std::atomic_bool is_running{true};

    constexpr const char* kUsage =
        "usage: program [port] [options]\n"
        "\n"
        "  --port N            HTTP port, 8266 by default\n"
        "  --state DIR         keep settings, modules and the password there between runs\n"
        "  --password P        panel password for /module; none by default\n"
        "\n"
        "the module store (docs/writing-effects.md):\n"
        "  --store             a lamp with the store: its effects are installed, not built in\n"
        "  --firmware BYTES    size of the firmware, 620 KB by default\n"
        "  --fw VERSION        its version, 2.1.0 by default\n"
        "  --key FILE          PEM with public keys to accept besides the store's own\n"
        "  --store-url URL     the storefront the page /store shows\n"
        "  --new               a lamp fresh from the box: no settings, a random password\n"
        "\n"
        "failures, for tests:\n"
        "  --fail no-space     every install finds the flash full\n"
        "  --fail drop         the connection breaks half way through every file\n"
        "  --fail drop-once    the same, the first time only\n"
        "  --crash NAME        this effect takes the lamp down after --crash-after seconds (3)\n"
        "  --restart-ms N      how long a restart takes, 1500 by default\n";

    struct Options
    {
        long port = 8266;
        std::string state;
        std::string password;
        bool passwordGiven = false;
        bool fresh = false;
        long restartMs = 1500;
        HttpServer::Drop drop = HttpServer::Drop::Never;
        std::string storeUrl = "https://ruvl.github.io/SmartLamp/";
        sim::StoreOptions store;
        // Set by a simulated restart for the process that follows it.
        std::string resume;
        sim::Boot boot = sim::Boot::PowerOn;
    };

    void sigint(int)
    {
        is_running = false;
    }

    uint32_t nowMs()
    {
        using namespace std::chrono;
        static const auto start = steady_clock::now();
        return uint32_t(duration_cast<milliseconds>(steady_clock::now() - start).count());
    }

    [[noreturn]] void refuse(const std::string& why)
    {
        fprintf(stderr, "sim: %s\n\n%s", why.c_str(), kUsage);
        exit(2);
    }

    long number(const std::string& name, const std::string& text)
    {
        char* end = nullptr;
        const long v = strtol(text.c_str(), &end, 10);
        if (text.empty() || *end != 0 || v < 0) refuse(name + ": not a number: " + text);
        return v;
    }

    // The keys built into the lamp.
    std::vector<sim::RsaKey> storeKeys()
    {
        std::vector<sim::RsaKey> keys;
        for (const auto& n : modules::kKeys)
        {
            const auto* p = reinterpret_cast<const uint8_t*>(n);
            keys.push_back({{p, p + sizeof(n)}, {1, 0, 1}});
        }
        return keys;
    }

    Options parseOptions(int argc, char** argv)
    {
        Options o;
        o.store.firmware = 620 * 1024;
        o.store.version = "2.1.0";
        o.store.keys = storeKeys();
        for (int i = 1; i < argc; ++i)
        {
            std::string name = argv[i], value;
            if (name == "-h" || name == "--help")
            {
                fputs(kUsage, stdout);
                exit(0);
            }
            // The bare port, as it has always been.
            if (name.rfind("--", 0) != 0)
            {
                o.port = number("port", name);
                continue;
            }
            if (name == "--store") { o.store.storeLamp = true; continue; }
            if (name == "--new") { o.fresh = true; continue; }

            if (const size_t eq = name.find('='); eq != std::string::npos)
            {
                value = name.substr(eq + 1);
                name.resize(eq);
            }
            else if (i + 1 < argc) value = argv[++i];
            else refuse(name + " needs a value");

            if (name == "--port") o.port = number(name, value);
            else if (name == "--state") o.state = value;
            else if (name == "--password") o.password = value, o.passwordGiven = true;
            else if (name == "--firmware") o.store.firmware = uint32_t(number(name, value));
            else if (name == "--fw") o.store.version = value;
            else if (name == "--store-url") o.storeUrl = value;
            else if (name == "--key")
            {
                std::ifstream in(value);
                const std::string pem((std::istreambuf_iterator<char>(in)), {});
                const auto keys = sim::parsePublicKeys(pem);
                if (keys.empty()) refuse("no public key in " + value);
                o.store.keys.insert(o.store.keys.end(), keys.begin(), keys.end());
            }
            else if (name == "--fail" && value == "no-space") o.store.noSpace = true;
            else if (name == "--fail" && value == "drop") o.drop = HttpServer::Drop::Always;
            else if (name == "--fail" && value == "drop-once") o.drop = HttpServer::Drop::Once;
            else if (name == "--crash") o.store.crashEffect = value;
            else if (name == "--crash-after") o.store.crashMs = uint32_t(number(name, value) * 1000);
            else if (name == "--restart-ms") o.restartMs = number(name, value);
            else if (name == "--resume") o.resume = value;
            else if (name == "--boot") o.boot = value == "crash" ? sim::Boot::Crash : sim::Boot::Restart;
            else refuse("unknown option: " + name + (value.empty() ? "" : " " + value));
        }
        if (o.port == 0 || o.port > 65535) refuse("no such port");
        if (o.store.firmware > 0xFF000) refuse("the firmware does not fit into its megabyte");
        return o;
    }

    // Eight digits are easy to type off the lamp.
    std::string randomPassword()
    {
        std::random_device random;
        std::string p;
        for (int i = 0; i < 8; ++i) p += char('0' + random() % 10);
        return p;
    }

    // The panel password: given, or the one a new lamp made up earlier.
    std::string password(const Options& o)
    {
        const fs::path file = fs::path(o.store.dir) / "password";
        std::string p = o.password;
        if (!o.passwordGiven && o.fresh) p = randomPassword();
        else if (!o.passwordGiven) std::getline(std::ifstream(file) >> std::ws, p);
        std::ofstream(file) << p << '\n';
        return p;
    }

    // A restart is a real one: the process replaces itself, so nothing but the
    // state directory carries over, and the registry is built from scratch.
    [[noreturn]] void reexec(int argc, char** argv, const std::string& dir, sim::Boot boot)
    {
        std::vector<std::string> args;
        for (int i = 0; i < argc; ++i)
        {
            const std::string a = argv[i];
            if (a.rfind("--resume=", 0) != 0 && a.rfind("--boot=", 0) != 0) args.push_back(a);
        }
        args.push_back("--resume=" + dir);
        args.push_back(boot == sim::Boot::Crash ? "--boot=crash" : "--boot=restart");
        std::vector<char*> raw;
        for (std::string& a : args) raw.push_back(a.data());
        raw.push_back(nullptr);
        fflush(stdout);
        execv("/proc/self/exe", raw.data());
        perror("sim: restart");
        exit(1);
    }
}

int main(int argc, char** argv)
{
    signal(SIGINT, sigint);
    signal(SIGTERM, sigint);
    // A browser closing the SSE stream must not kill the simulator: with
    // SIGPIPE ignored, write() to a dead socket fails with EPIPE and
    // HttpServer::broadcast() drops the client on the next frame.
    signal(SIGPIPE, SIG_IGN);

    Options options = parseOptions(argc, argv);
    const bool resumed = !options.resume.empty();
    const bool temporary = options.state.empty();
    std::string& dir = options.store.dir;
    if (resumed)
    {
        dir = options.resume;
        // What a new lamp made up is in the directory by now.
        options.fresh = false;
        if (options.drop == HttpServer::Drop::Once) options.drop = HttpServer::Drop::Never;
        for (long waited = 0; is_running && waited < options.restartMs; waited += 10)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    else if (temporary)
    {
        std::string name = (fs::temp_directory_path() / "smartlamp-sim-XXXXXX").string();
        if (mkdtemp(name.data()) == nullptr)
        {
            perror(name.c_str());
            return 1;
        }
        dir = name;
    }
    else
    {
        dir = options.state;
        std::error_code failed;
        fs::create_directories(dir, failed);
        if (failed) refuse("cannot make " + dir);
        if (options.fresh)
            for (const char* f : {"settings.json", "store.json", "flash.bin", "password"}) fs::remove(fs::path(dir) / f, failed);
    }

    const std::string panel = password(options);
    if (options.fresh) printf("new lamp, panel password %s\n", panel.c_str());

    hal::simStorageFile(dir + "/settings.json");
    sim::ModuleStore store;
    HttpServer http;
    store.begin(options.store, options.boot, [&](sim::Boot why)
    {
        // A crash loses what the lamp had not saved yet, a restart does not.
        if (why == sim::Boot::Restart) hal::storage().flush();
        http.close();
        reexec(argc, argv, dir, why);
    });
    app::lamp().begin();

    int result = 0;
    if (http.begin(uint16_t(options.port)))
    {
        http.setFrameGrabber([](uint8_t* out) { hal::simSnapshot(out, app::lamp().indexMap()); });
        http.setModules(&store, panel);
        http.setStoreUrl(options.storeUrl);
        http.setDrop(options.drop);
    }
    else
    {
        fprintf(stderr, "sim: cannot listen on %ld\n", options.port);
        is_running = false;
        result = 1;
    }

    while (is_running)
    {
        const uint32_t now = nowMs();

        app::lamp().tick(now);
        app::lamp().render(now);

        http.serve();
        store.tick(now);
        http.broadcast();

        std::this_thread::sleep_for(std::chrono::milliseconds(kFrameMs));
    }

    http.close();
    hal::storage().flush();
    std::error_code ignored;
    if (temporary) fs::remove_all(dir, ignored);
    return result;
}
