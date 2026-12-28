#pragma once
// The beacon: "I am thinking of you", from one lamp of a pair to the other.
//
// The lamp that is called glows from its foot, breathing, until somebody
// touches it or half an hour has passed; the lamp that called gets one soft
// wave when the greeting has left and another when it has been seen. The
// state, the timing and the picture are here; who sends what over the network
// is net/Mqtt.cpp, which gesture means what is app/Lamp.cpp.
//
// The picture is laid over a finished frame of the effect, whose own colours
// step back meanwhile. All times are millis(), which may wrap.

#include <stdint.h>

#include "Env.h"
#include "Frame.h"

namespace core
{
    class Beacon
    {
    public:
        // A second greeting while the lamp is still called adds nothing: it
        // only starts the half hour again.
        static constexpr uint32_t kCallMs = 30 * 60000u;
        // Greetings go out no more often than this.
        static constexpr uint16_t kSendGapMs = 5000;

        // --- the lamp that is called ---
        void call(uint32_t nowMs);
        [[nodiscard]] bool calling() const { return show_ == Show::Call; }
        // Seen: the glow goes out softly. True if the lamp was being called.
        bool answer(uint32_t nowMs);

        // --- the lamp that calls ---
        // Whether to send now; true starts the gap, step() ends it.
        bool maySend(uint32_t nowMs);
        void sent(uint32_t nowMs);
        // The other lamp has been touched. Shown only if this one is waiting:
        // the lamp does not light up at night over somebody else's message.
        void seen(uint32_t nowMs);
        void failed(uint32_t nowMs) { start(Show::Failed, nowMs); }

        // Ends what has run out; call it every loop. True when a call ended
        // with nobody having touched the lamp.
        bool step(uint32_t nowMs);

        // --- the picture ---
        [[nodiscard]] bool active() const { return show_ != Show::None; }

        // How bright, in percent, the picture is on a lamp that is off or
        // nearly so: the owner's brightness within limits that can be seen by
        // day and do not hurt at night or when the time is not known.
        static uint8_t percent(uint8_t owners, const Clock& clock);

        // `keep`: what is left of the effect's light where the picture is
        // dark, 255 for all of it.
        void draw(Frame& f, uint32_t nowMs, uint8_t keep) const;

    private:
        enum class Show : uint8_t { None, Call, Leaving, Sent, Seen, Failed };

        void start(Show s, uint32_t nowMs);

        Show show_ = Show::None;
        bool waiting_ = false; // sent, not seen yet
        bool gap_ = false; // a greeting has just gone out
        uint32_t startMs_ = 0; // of the picture
        uint32_t calledMs_ = 0; // the last greeting received
        uint32_t sentMs_ = 0;
        uint32_t leftMs_ = 0; // Leaving: since when; the breathing goes on under it
    };
}
