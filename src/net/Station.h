#pragma once
// When to try the home network, when to leave the radio alone, and what to
// tell the owner. Decisions only, no radio: Wifi.cpp carries them out, and
// test/test_station plays the router.
//
// The lamp never gives up on a saved network: after a power cut the router
// comes up minutes later than the lamp. But the ESP8266 has one radio, and
// while the station searches it hops over the channels and a phone cannot hold
// on to the lamp's own access point. So the attempts take turns with rests,
// and wait while somebody is on the access point - for a while: a tablet that
// joined by itself must not keep the lamp off the network for good.

#include <stdint.h>

namespace net
{
    enum class JoinFailure : uint8_t { None, Password, NotFound, NoAnswer };

    class Station
    {
    public:
        enum class Act : uint8_t { None, Connect, Stop };

        static constexpr uint32_t kTryMs = 20000;
        // A lost connection the SDK repairs on its own, without our help.
        static constexpr uint32_t kLostMs = 60000;
        static constexpr uint32_t kRestMs = 30000;
        static constexpr uint32_t kLongRestMs = 120000;
        static constexpr uint8_t kShortRests = 12; // ten minutes of them
        static constexpr uint32_t kGuestMs = 10 * 60 * 1000;
        // Dropping a live connection takes the SDK a moment, in which it still
        // reports the old one.
        static constexpr uint32_t kSettleMs = 1000;

        // No network to connect to.
        void forget() { state_ = State::Off; }

        // An attempt has just been started. `watched`: the owner asked for it
        // and waits for the verdict, so it comes as soon as it is certain, and
        // the phone on the access point is no reason to stop.
        void started(uint32_t now, bool watched, bool wasUp)
        {
            begin(now, kTryMs);
            watched_ = watched;
            stale_ = wasUp;
            rests_ = 0;
        }

        // Why the SDK's last try failed (802.11 and Espressif reason codes).
        void reason(uint8_t code)
        {
            switch (code)
            {
            case 2: // AUTH_EXPIRE, 4WAY_HANDSHAKE_TIMEOUT and the like: what a
            case 15: // router answers a wrong password with
            case 23:
            case 202:
            case 204: bump(refused_);
                break;
            case 201: bump(missing_);
                break;
            default: break;
            }
        }

        Act tick(uint32_t now, bool up, bool guests)
        {
            const uint32_t spent = now - since_;
            if (stale_ && (!up || spent >= kSettleMs)) stale_ = false;
            if (stale_) up = false;

            if (up)
            {
                if (state_ != State::Off) state_ = State::Up;
                rests_ = 0;
                return Act::None;
            }
            switch (state_)
            {
            case State::Off: return Act::None;
            case State::Up:
                begin(now, kLostMs);
                watched_ = false;
                return Act::None;
            case State::Trying:
                {
                    // One refusal happens with the right password too, on a
                    // weak signal; the second in a row does not.
                    const bool certain = watched_ && (refused_ >= 2 || missing_ >= 3);
                    if (certain || spent >= window_)
                    {
                        failure_ = refused_ != 0 ? JoinFailure::Password
                                 : missing_ != 0 ? JoinFailure::NotFound
                                 : JoinFailure::NoAnswer;
                        return rest(now);
                    }
                    if (guests && !watched_ && !insist_) return rest(now);
                    return Act::None;
                }
            case State::Resting:
                if (spent < (rests_ <= kShortRests ? kRestMs : kLongRestMs)) return Act::None;
                if (guests && spent < kGuestMs) return Act::None;
                begin(now, kTryMs);
                watched_ = false;
                insist_ = guests; // waited long enough for them to leave
                return Act::Connect;
            }
            return Act::None;
        }

        [[nodiscard]] bool trying() const { return state_ == State::Trying; }

        // Once for every attempt that ran out.
        JoinFailure takeFailure()
        {
            const JoinFailure f = failure_;
            failure_ = JoinFailure::None;
            return f;
        }

    private:
        enum class State : uint8_t { Off, Trying, Resting, Up };

        static void bump(uint8_t& n)
        {
            if (n < 255) ++n;
        }

        void begin(uint32_t now, uint32_t window)
        {
            state_ = State::Trying;
            since_ = now;
            window_ = window;
            refused_ = missing_ = 0;
            stale_ = insist_ = false;
            failure_ = JoinFailure::None;
        }

        Act rest(uint32_t now)
        {
            state_ = State::Resting;
            since_ = now;
            bump(rests_);
            return Act::Stop;
        }

        State state_ = State::Off;
        bool watched_ = false;
        bool stale_ = false;
        bool insist_ = false;
        uint8_t refused_ = 0;
        uint8_t missing_ = 0;
        uint8_t rests_ = 0;
        JoinFailure failure_ = JoinFailure::None;
        uint32_t since_ = 0;
        uint32_t window_ = kTryMs;
    };
}
