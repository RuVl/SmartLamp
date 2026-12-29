#pragma once
// When to try the home network, when to open the lamp's own one, and what to
// tell the owner. Decisions only, no radio: Wifi.cpp carries them out, and
// test/test_station plays the router.
//
// A lamp that is switched on, or loses its network, first looks for the saved
// one alone: the SDK searches without a pause. After kAloneMs it opens its own
// access point, so that somebody can reach it, and from then on it looks and
// does not try: the ESP8266 has one radio, and a station that keeps trying
// hops over the channels all the time, where no phone can hold on to the
// access point. A look is one channel at a time, a tenth of a second away from
// the access point. When the saved network is there, the lamp joins it. That
// moves the access point to the router's channel and throws phones off it, so
// it waits while somebody has the panel or the setup page open - for a while:
// a tablet left on the panel must not keep the lamp off the network for good.
//
// It never gives up: after a power cut the router comes up minutes later than
// the lamp.

#include <stdint.h>

namespace net
{
    enum class JoinFailure : uint8_t { None, Password, NotFound, NoAnswer };

    class Station
    {
    public:
        enum class Act : uint8_t
        {
            None,
            Connect,
            Stop,
            Look, // for the saved network on channel(); scanned() ends it
        };

        // What the lamp is like at this moment.
        struct Around
        {
            bool up = false; // the SDK says it is connected
            bool ap = false; // the access point is wanted open whatever the station does
            bool inUse = false; // somebody has a page of the lamp's open
            bool radioTaken = false; // the setup page's own scan is running
        };

        static constexpr uint32_t kAloneMs = 50000;
        static constexpr uint32_t kTryMs = 20000;
        // Thirteen channels, so a router that came up is seen within 13 s.
        static constexpr uint32_t kLookEveryMs = 1000;
        static constexpr uint8_t kChannels = 13;
        static constexpr uint32_t kLookLostMs = 5000; // the SDK never answered
        // After it was there and did not let the lamp in.
        static constexpr uint32_t kRestMs = 30000;
        static constexpr uint32_t kLongRestMs = 120000;
        static constexpr uint8_t kShortRests = 12; // ten minutes of them
        // A hidden network may not show itself however long one looks.
        static constexpr uint32_t kBlindMs = 5 * 60 * 1000;
        static constexpr uint32_t kInUseMs = 10 * 60 * 1000;
        // Dropping a live connection takes the SDK a moment, in which it still
        // reports the old one.
        static constexpr uint32_t kSettleMs = 1000;

        // No network to connect to.
        void forget() { state_ = State::Off; }

        // The search has just been started. `watched`: the owner asked for it
        // and waits for the verdict, so it comes as soon as it is certain.
        void started(uint32_t now, bool watched, bool wasUp)
        {
            begin(now, watched ? State::Joining : State::Alone);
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

        // What came of Act::Look.
        void scanned(bool found)
        {
            if (state_ != State::Searching || !looking_) return;
            looking_ = false;
            found_ = found;
        }

        Act tick(uint32_t now, const Around& a)
        {
            const uint32_t spent = now - since_;
            bool up = a.up;
            if (stale_ && (!up || spent >= kSettleMs)) stale_ = false;
            if (stale_) up = false;

            if (up)
            {
                if (state_ != State::Off) state_ = State::Up;
                return Act::None;
            }
            switch (state_)
            {
            case State::Off: return Act::None;
            case State::Up:
                // The SDK repairs a lost connection on its own.
                begin(now, State::Alone);
                watched_ = false;
                rests_ = 0;
                return Act::None;
            case State::Alone:
                if (spent >= kAloneMs) return fail(now);
                if (a.ap) return search(now);
                return Act::None;
            case State::Joining:
                {
                    // One refusal happens with the right password too, on a
                    // weak signal; the second in a row does not.
                    const bool certain = blind_ ? missing_ != 0 : watched_ && (refused_ >= 2 || missing_ >= 3);
                    if (!certain && spent < kTryMs) return Act::None;
                    if (!blind_) bump(rests_);
                    return fail(now);
                }
            case State::Searching: return look(now, spent, a);
            }
            return Act::None;
        }

        // An attempt is under way.
        [[nodiscard]] bool trying() const { return alone() || state_ == State::Joining; }

        // Without the access point: nobody needs it yet.
        [[nodiscard]] bool alone() const { return state_ == State::Alone; }

        // The access point has to be open.
        [[nodiscard]] bool searching() const { return state_ == State::Searching; }

        [[nodiscard]] bool looking() const { return searching() && looking_; }
        [[nodiscard]] uint8_t channel() const { return channel_; }

        // Once for every attempt that ran out.
        JoinFailure takeFailure()
        {
            const JoinFailure f = failure_;
            failure_ = JoinFailure::None;
            return f;
        }

    private:
        enum class State : uint8_t { Off, Alone, Searching, Joining, Up };

        static void bump(uint8_t& n)
        {
            if (n < 255) ++n;
        }

        void begin(uint32_t now, State state)
        {
            state_ = state;
            since_ = now;
            refused_ = missing_ = 0;
            stale_ = blind_ = false;
            failure_ = JoinFailure::None;
        }

        Act fail(uint32_t now)
        {
            failure_ = refused_ != 0 ? JoinFailure::Password
                     : missing_ != 0 ? JoinFailure::NotFound
                     : JoinFailure::NoAnswer;
            return search(now);
        }

        Act search(uint32_t now)
        {
            state_ = State::Searching;
            since_ = lookedAt_ = now;
            channel_ = 0;
            looking_ = found_ = false;
            return Act::Stop;
        }

        Act join(uint32_t now, bool blind)
        {
            begin(now, State::Joining);
            watched_ = false;
            blind_ = blind;
            return Act::Connect;
        }

        Act look(uint32_t now, uint32_t spent, const Around& a)
        {
            uint32_t wait = rests_ == 0 ? 0 : rests_ <= kShortRests ? kRestMs : kLongRestMs;
            if (a.inUse) wait = kInUseMs;
            if (spent < wait)
            {
                found_ = false; // it may be gone by then
                return Act::None;
            }
            if (looking_ && now - lookedAt_ < kLookLostMs) return Act::None;
            looking_ = false;
            if (a.radioTaken || now - lookedAt_ < kLookEveryMs) return Act::None;
            if (found_) return join(now, false);
            if (channel_ == kChannels)
            {
                channel_ = 0;
                rests_ = 0; // it is off: no reason to wait once it is back
                if (spent >= kBlindMs) return join(now, true);
            }
            ++channel_;
            lookedAt_ = now;
            looking_ = true;
            return Act::Look;
        }

        State state_ = State::Off;
        bool watched_ = false;
        bool stale_ = false;
        bool blind_ = false;
        bool looking_ = false;
        bool found_ = false;
        uint8_t channel_ = 0;
        uint8_t refused_ = 0;
        uint8_t missing_ = 0;
        uint8_t rests_ = 0;
        JoinFailure failure_ = JoinFailure::None;
        uint32_t since_ = 0;
        uint32_t lookedAt_ = 0;
    };
}
