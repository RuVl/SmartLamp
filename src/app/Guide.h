#pragma once
// What the matrix shows instead of an effect while the lamp is being set up:
// its password, how the connection is going, the address it got.
//
// A small picture on the top rows says what the running text below is about,
// so a glance in the middle of a line is enough. The person reading it holds a
// phone and has never seen the lamp before: the text is slow, repeats, and
// keeps to the columns that face one side.
//
// Knows nothing about WiFi: net/Setup.cpp decides what to show. Exists on the
// heap only while something is shown (app::Lamp::guide()).

#include <stdint.h>

#include "core/Frame.h"

namespace app
{
    enum class Scene : uint8_t
    {
        Setup, // a: the password of the lamp's network; until replaced
        Connecting, // until replaced
        Connected, // a: address by name, b: address by number; twice, then over
        BadPassword, // these three once, then back to Setup if it was shown
        NotFound,
        NoAnswer,
    };

    class Guide
    {
    public:
        // Starts a scene from its beginning. Null texts keep what was there.
        void show(Scene scene, const char* a = nullptr, const char* b = nullptr);

        [[nodiscard]] Scene scene() const { return scene_; }

        // Draws the whole frame. False once there is nothing left to show.
        bool render(core::Frame& f, uint16_t dtMs);

    private:
        void begin(Scene scene);

        // False when the scene is over; otherwise the next page is set up.
        bool nextPage();

        Scene scene_ = Scene::Setup;
        uint8_t page_ = 0;
        uint8_t round_ = 0;
        bool leaving_ = false;
        uint16_t fadeMs_ = 0;
        uint32_t pageMs_ = 0;
        uint32_t sceneMs_ = 0;
        char a_[64 + 2] = {}; // a WPA2 password is 63 bytes at most, or 12 and two spaces
        char b_[16] = {}; // an IPv4 address
        bool haveSetup_ = false;
    };
}
