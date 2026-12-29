#pragma once
// The self-update as a sequence of small steps, against an abstract board: the
// host tests cut the connection, the flash and the signature at every one of
// them. SelfUpdate.cpp is the real board.
//
// Order: read the signed update file and decide; module files the new firmware
// will need; the firmware; read the staged image back and compare its hash; ask
// once more whether the lamp is in use. Nothing the lamp runs from has been
// touched by then and nothing tells the boot loader to: that is the caller's,
// right before it restarts. Until there giving up is closing the connection and
// forgetting what was fetched.

#include "SelfUpdatePlan.h"

namespace net::update
{
    constexpr size_t kSignature = 384;
    constexpr size_t kBuffer = 512;

    enum class Error : uint8_t
    {
        None,
        NoConnection, // or it kept breaking
        NotFound,     // for the update file itself: no firmware has been published
        Redirected,   // the store has moved
        Refused,      // some other HTTP answer
        Changed,      // the file is not the size it was, or not the one signed for
        BadFile,      // the update file does not read
        OtherLamp,
        BadSignature,
        NoMemory,
        Flash,
        TooLong,      // the lamp has been without its panel long enough
    };

    class Board
    {
    public:
        virtual ~Board() = default;

        // --- one connection to the store ---
        virtual bool open() = 0; // may block for the handshake
        virtual bool isOpen() = 0; // or there is something left to read
        virtual size_t read(uint8_t* to, size_t max) = 0; // 0: nothing yet
        // Asks for the bytes [from, to) of a file; to = 0: to its end.
        virtual bool ask(const char* path, uint32_t from, uint32_t to) = 0;
        virtual void close() = 0;
        // The most to ask for at once: a TLS record must fit the lamp's buffer
        // and the store's server does not negotiate its size. 0: no limit.
        virtual uint32_t pieceMax() = 0;

        // --- trust ---
        virtual void hashStart() = 0;
        virtual void hashAdd(const uint8_t* data, size_t len) = 0;
        virtual void hashEnd(uint8_t (&out)[32]) = 0;
        virtual Error verify(const uint8_t (&hash)[32], const uint8_t* signature) = 0;

        // --- the staging area; none of it is what the lamp runs from ---
        // Will the new firmware need this module fetched again? If so it is
        // noted down, in flash: the list may be long and the heap is not.
        virtual void consider(const Release& r, const ModuleFile& m) = 0;
        virtual uint8_t modules() = 0;
        virtual bool module(uint8_t i, ModuleFile& m) = 0;
        virtual bool stageModule(uint8_t i, uint32_t size) = 0;
        virtual bool stageFirmware(uint32_t size) = 0;
        virtual bool write(const uint8_t* data, size_t len) = 0; // to the one staged last
        virtual bool readFirmware(uint32_t at, uint8_t* to, size_t len) = 0;
        virtual void drop() = 0; // forget whatever is staged: no restart may install it

        // --- the lamp around it ---
        // Is there no room for a connection beside the panel and MQTT?
        virtual bool tight() = 0;
        // The panel and MQTT make room, only the effect goes on.
        virtual void light(bool on) = 0;
        virtual void situation(Situation& s) = 0;
        virtual bool inUse() = 0; // by its owner, and not for a day on end
    };

    // One file, in ranges, over as many connections as it takes.
    class Download
    {
    public:
        enum class Step : uint8_t { Going, Data, Done, Failed };

        void start(const char* path, uint32_t size)
        {
            path_ = path;
            size_ = size;
            total_ = size;
            at_ = 0;
            brokeAt_ = 0;
            tries_ = 0;
            error_ = Error::None;
            restMs_ = 0;
            state_ = State::Next;
        }

        // On Data, `len` new bytes of the file are at `data` until the next call.
        Step step(Board& b, uint32_t nowMs, uint8_t* buffer, const uint8_t*& data, size_t& len)
        {
            switch (state_)
            {
            case State::Next:
                if (total_ != 0 && at_ == total_) return Step::Done;
                if (nowMs - restedMs_ < restMs_) return Step::Going;
                restMs_ = 0;
                if (!b.isOpen())
                {
                    b.close();
                    if (!b.open()) return broke(b, nowMs);
                }
                {
                    uint32_t to = b.pieceMax() == 0 ? 0 : at_ + b.pieceMax();
                    if (total_ != 0 && to > total_) to = total_;
                    if (!b.ask(path_, at_, to)) return broke(b, nowMs);
                }
                status_ = 0;
                length_ = 0;
                from_ = 0;
                answerTotal_ = 0;
                close_ = false;
                haveLength_ = false;
                lineAt_ = 0;
                heardMs_ = nowMs;
                state_ = State::Head;
                return Step::Going;

            case State::Head:
            case State::Body:
                break;
            }

            const size_t n = b.read(buffer, state_ == State::Body && left_ < kBuffer ? left_ : kBuffer);
            if (n == 0)
            {
                if (!b.isOpen() || nowMs - heardMs_ > kSilenceMs) return broke(b, nowMs);
                return Step::Going;
            }
            heardMs_ = nowMs;

            size_t i = 0;
            if (state_ == State::Head)
            {
                while (i < n && !headChar(char(buffer[i++]))) {}
                if (lineAt_ != kHeadOver) return Step::Going;
                const Step s = answer(b, nowMs);
                if (s != Step::Data) return s;
                state_ = State::Body;
            }

            size_t got = n - i;
            if (got > left_) return broke(b, nowMs); // more than it announced: not HTTP we understand
            left_ -= uint32_t(got);
            // A server that does not do ranges starts from the beginning.
            const size_t skip = got < skip_ ? got : skip_;
            skip_ -= uint32_t(skip);
            data = buffer + i + skip;
            len = got - skip;
            at_ += uint32_t(len);
            if (left_ == 0)
            {
                state_ = State::Next;
                if (close_) b.close();
            }
            return len != 0 ? Step::Data : Step::Going;
        }

        [[nodiscard]] uint32_t at() const { return at_; }
        [[nodiscard]] uint32_t total() const { return total_; }
        [[nodiscard]] Error error() const { return error_; }

    private:
        enum class State : uint8_t { Next, Head, Body };
        static constexpr uint32_t kSilenceMs = 15000;
        static constexpr uint8_t kTries = 5; // without a single new byte
        static constexpr uint8_t kHeadOver = 255;

        Step fail(Board& b, Error e)
        {
            b.close();
            error_ = e;
            return Step::Failed;
        }

        Step broke(Board& b, uint32_t nowMs)
        {
            b.close();
            if (at_ != brokeAt_) tries_ = 0;
            brokeAt_ = at_;
            if (++tries_ >= kTries) return fail(b, Error::NoConnection);
            restMs_ = 1000u << tries_;
            restedMs_ = nowMs;
            state_ = State::Next;
            return Step::Going;
        }

        // One character of the answer's head; true after its last one.
        bool headChar(char c)
        {
            if (c == '\r') return false;
            if (c != '\n')
            {
                if (lineAt_ < sizeof(line_) - 1) line_[lineAt_++] = c;
                return false;
            }
            line_[lineAt_] = 0;
            if (lineAt_ == 0 && status_ != 0)
            {
                lineAt_ = kHeadOver;
                return true;
            }
            headLine();
            lineAt_ = 0;
            return false;
        }

        void headLine()
        {
            const char* v;
            if (status_ == 0)
            {
                // "HTTP/1.1 206 Partial Content"
                v = strchr(line_, ' ');
                uint32_t code = 0;
                if (field(FSTR("http/1.")) != nullptr && v != nullptr) readNumber(++v, 999, code);
                status_ = code >= 100 ? uint16_t(code) : 999;
                return;
            }
            if ((v = field(FSTR("content-length:"))) != nullptr) haveLength_ = readNumber(v, UINT32_MAX, length_);
            else if ((v = field(FSTR("content-range:"))) != nullptr)
            {
                // "bytes 0-1023/654032"
                uint32_t last = 0;
                while (*v != ' ' && *v != 0) ++v;
                while (*v == ' ') ++v;
                if (!(readNumber(v, UINT32_MAX, from_) && *v++ == '-' && readNumber(v, UINT32_MAX, last) && *v++ == '/' &&
                      readNumber(v, UINT32_MAX, answerTotal_)))
                    answerTotal_ = 0;
            }
            else if ((v = field(FSTR("connection:"))) != nullptr) close_ = (*v | 0x20) == 'c';
        }

        // The value of the header line if it is this one; names come in any case.
        const char* field(core::Flash name) const
        {
            const char* s = line_;
            for (size_t i = 0; name.at(i) != 0; ++i, ++s)
                if ((*s >= 'A' && *s <= 'Z' ? *s + 32 : *s) != char(name.at(i))) return nullptr;
            while (*s == ' ') ++s;
            return s;
        }

        // The head is in: is this what was asked for? Data if so.
        Step answer(Board& b, uint32_t nowMs)
        {
            if (status_ == 404) return fail(b, Error::NotFound);
            if (status_ >= 300 && status_ < 400) return fail(b, Error::Redirected);
            if (status_ >= 500 || status_ == 429) return broke(b, nowMs); // it may get better
            if ((status_ != 200 && status_ != 206) || !haveLength_) return fail(b, Error::Refused);

            const uint32_t total = status_ == 200 ? length_ : answerTotal_;
            if (total == 0) return fail(b, Error::Refused);
            if (status_ == 206 && (from_ != at_ || length_ == 0 || length_ > total - at_)) return fail(b, Error::Refused);
            if (total_ != 0 && total != total_) return fail(b, Error::Changed);
            if (total > kFirmwareMax) return fail(b, Error::Changed);
            total_ = total;
            left_ = length_;
            skip_ = status_ == 200 ? at_ : 0;
            return Step::Data;
        }

        const char* path_ = nullptr;
        uint32_t size_ = 0, total_ = 0, at_ = 0;
        uint32_t brokeAt_ = 0;
        uint32_t restMs_ = 0, restedMs_ = 0, heardMs_ = 0;
        uint32_t length_ = 0, from_ = 0, answerTotal_ = 0;
        uint32_t left_ = 0, skip_ = 0;
        char line_[72] = {};
        uint8_t lineAt_ = 0;
        uint16_t status_ = 0;
        uint8_t tries_ = 0;
        bool close_ = false, haveLength_ = false;
        State state_ = State::Next;
        Error error_ = Error::None;
    };

    enum class Outcome : uint8_t
    {
        Working,
        Decided, // nothing to do now, decision() says why
        InUse,   // it is time, but the lamp is wanted for something else
        Failed,  // error() says why; nothing has changed
        Ready,   // fetched and checked; the caller tells the boot loader and restarts
    };

    class Flow
    {
    public:
        enum class Phase : uint8_t { Plan, Signature, Modules, Firmware, Reading, Over };

        Flow(Board& b, const Self& self) : b_(b), reader_(self, consider, this) {}

        void start(uint32_t nowMs)
        {
            startedMs_ = nowMs;
            b_.drop();
            if (b_.tight()) lighten();
            b_.hashStart();
            const core::Flash what = signedAs();
            for (size_t i = 0; what.at(i) != 0; ++i)
            {
                const uint8_t c = what.at(i);
                b_.hashAdd(&c, 1);
            }
            get_.start(planPath_, 0);
        }

        // `path` must outlive the flow.
        void setPlan(const char* path) { planPath_ = path; }

        Outcome step(uint32_t nowMs)
        {
            if (phase_ != Phase::Over && nowMs - startedMs_ > kTooLongMs) return fail(Error::TooLong);
            switch (phase_)
            {
            case Phase::Plan: return plan(nowMs);
            case Phase::Signature: return signature(nowMs);
            case Phase::Modules:
            case Phase::Firmware: return file(nowMs);
            case Phase::Reading: return readBack();
            case Phase::Over: break;
            }
            return outcome_;
        }

        [[nodiscard]] const Release& release() const { return reader_.release(); }
        [[nodiscard]] Decision decision() const { return decision_; }
        [[nodiscard]] uint32_t due() const { return due_; }
        [[nodiscard]] Error error() const { return error_; }
        [[nodiscard]] Phase phase() const { return phase_; }
        // Did the file pass its signature check? Then release() can be believed.
        [[nodiscard]] bool trusted() const { return trusted_; }
        [[nodiscard]] uint32_t received() const { return get_.at(); }

    private:
        // Twelve minutes: ten times what the download takes on a good day.
        static constexpr uint32_t kTooLongMs = 12 * 60 * 1000;
        static constexpr uint32_t kHeapWaitMs = 10000;

        static void consider(void* flow, const Release& r, const ModuleFile& m)
        {
            static_cast<Flow*>(flow)->b_.consider(r, m);
        }

        void lighten()
        {
            if (!light_) b_.light(true);
            light_ = true;
        }

        Outcome over(Outcome o)
        {
            phase_ = Phase::Over;
            outcome_ = o;
            b_.close();
            if (o != Outcome::Ready)
            {
                b_.drop();
                if (light_) b_.light(false);
            }
            return o;
        }

        Outcome fail(Error e)
        {
            error_ = e;
            return over(Outcome::Failed);
        }

        Outcome plan(uint32_t nowMs)
        {
            const uint8_t* data = nullptr;
            size_t len = 0;
            const uint32_t at = get_.at();
            switch (get_.step(b_, nowMs, buffer_, data, len))
            {
            case Download::Step::Going: return Outcome::Working;
            case Download::Step::Failed: return fail(get_.error());
            case Download::Step::Done:
                b_.close(); // its memory is wanted for the signature
                b_.hashEnd(hash_);
                signedMs_ = nowMs;
                phase_ = Phase::Signature;
                return Outcome::Working;
            case Download::Step::Data: break;
            }
            if (get_.total() <= kSignature || get_.total() > kFileMax) return fail(Error::BadFile);
            const uint32_t text = get_.total() - kSignature;
            const size_t words = at >= text ? 0 : len < text - at ? len : text - at;
            b_.hashAdd(data, words);
            reader_.feed(data, words);
            if (words < len) memcpy(signature_ + (at + words - text), data + words, len - words);
            return Outcome::Working;
        }

        Outcome signature(uint32_t nowMs)
        {
            const Error e = b_.verify(hash_, signature_);
            // The connection's memory may take a moment to come back.
            if (e == Error::NoMemory && nowMs - signedMs_ < kHeapWaitMs) return Outcome::Working;
            if (e != Error::None) return fail(e);
            if (reader_.otherLamp()) return fail(Error::OtherLamp);
            if (!reader_.complete()) return fail(Error::BadFile);
            trusted_ = true;

            Situation s{};
            b_.situation(s);
            decision_ = decide(release(), s, due_);
            if (decision_ != Decision::Now) return over(Outcome::Decided);
            asked_ = s.asked;
            if (!asked_ && b_.inUse()) return over(Outcome::InUse);
            lighten();
            phase_ = Phase::Modules;
            index_ = 0;
            return next();
        }

        // Starts the next file: the modules first, being small, then the firmware.
        Outcome next()
        {
            b_.hashStart();
            if (index_ < b_.modules())
            {
                if (!b_.module(index_, module_) || !b_.stageModule(index_, module_.size)) return fail(Error::Flash);
                get_.start(module_.path, module_.size);
                return Outcome::Working;
            }
            phase_ = Phase::Firmware;
            if (!b_.stageFirmware(release().size)) return fail(Error::Flash);
            get_.start(release().path, release().size);
            return Outcome::Working;
        }

        Outcome file(uint32_t nowMs)
        {
            const uint8_t* data = nullptr;
            size_t len = 0;
            switch (get_.step(b_, nowMs, buffer_, data, len))
            {
            case Download::Step::Going: return Outcome::Working;
            case Download::Step::Failed: return fail(get_.error());
            case Download::Step::Data:
                if (phase_ == Phase::Modules) b_.hashAdd(data, len);
                return b_.write(data, len) ? Outcome::Working : fail(Error::Flash);
            case Download::Step::Done: break;
            }
            if (phase_ == Phase::Firmware)
            {
                b_.close();
                phase_ = Phase::Reading;
                readAt_ = 0;
                return Outcome::Working;
            }
            // A module checks itself once more when it is installed; this is
            // against a file that was replaced between the two requests.
            b_.hashEnd(hash_);
            if (memcmp(hash_, module_.sha, sizeof(hash_)) != 0) return fail(Error::Changed);
            ++index_;
            return next();
        }

        // Hashed as it lies in flash, not as it arrived: one check for the
        // network and for the writing.
        Outcome readBack()
        {
            const uint32_t left = release().size - readAt_;
            const size_t n = left < kBuffer ? left : kBuffer;
            if (!b_.readFirmware(readAt_, buffer_, n)) return fail(Error::Flash);
            b_.hashAdd(buffer_, n);
            readAt_ += uint32_t(n);
            if (readAt_ < release().size) return Outcome::Working;
            b_.hashEnd(hash_);
            if (memcmp(hash_, release().sha, sizeof(hash_)) != 0) return fail(Error::Changed);
            // Minutes after the first look: the alarm may have begun since.
            if (!asked_ && b_.inUse()) return over(Outcome::InUse);
            return over(Outcome::Ready);
        }

        Board& b_;
        const char* planPath_ = "update-1.slu";
        Download get_;
        ReleaseReader reader_;
        alignas(4) uint8_t buffer_[kBuffer] = {};
        uint8_t signature_[kSignature] = {};
        uint8_t hash_[32] = {};
        ModuleFile module_;
        uint32_t startedMs_ = 0, signedMs_ = 0, due_ = 0, readAt_ = 0;
        uint8_t index_ = 0;
        Phase phase_ = Phase::Plan;
        Outcome outcome_ = Outcome::Working;
        Decision decision_ = Decision::UpToDate;
        Error error_ = Error::None;
        bool light_ = false, trusted_ = false, asked_ = false;
    };
}
