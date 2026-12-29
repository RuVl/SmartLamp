#pragma once
// The lamp itself: what is on the matrix, how bright, and what changed.
//
// This is the only place that knows about all three of core, hal and the
// effect catalogue. Effects stay ignorant of it; the network layer drives it
// through the setters and watches it through consumeChanged().
//
// render() runs from loop() while the setters are called from loop(), from
// the panel's WebSocket callback and from the MQTT client - the latter two in
// the SDK's sys context, which gets its turn whenever loop() yields. There is
// no lock between them. The setters never touch the transition: they store what the owner
// wants (wantOn_, wantEffect_, single atomic words), and render() compares
// that with what is on the matrix at the start of every frame and drives the
// fade itself.

#include <stdint.h>

#include <atomic>
#include <memory>

#include "Guide.h"
#include "core/Beacon.h"
#include "core/Env.h"
#include "core/Favourites.h"
#include "core/Frame.h"
#include "core/Matrix.h"
#include "core/Registry.h"
#include "core/Routine.h"
#include "hal/Button.h"

namespace app
{
    // What the corner pixel tells the owner. Anything but Ok is drawn over the
    // effect so the lamp can be diagnosed without opening the case.
    enum class Status : uint8_t { Ok, AccessPoint, NoWifi, NoBroker, Updating };

    // What the beacon (core/Beacon.h) has for the paired lamp.
    enum class BeaconOut : uint8_t { None, Greeting, Answer };

    // What the active effect's render() costs on this board, in microseconds:
    // an exponential average over the last quarter second or so, and the
    // slowest frame of the last one to two seconds. Interrupts and the SDK
    // land inside the span too, so the max is the noisier figure. Both zero
    // until the effect has drawn a frame.
    struct RenderCost
    {
        uint16_t avgUs;
        uint16_t maxUs;
        // Frames timed since the effect was built, saturating at 255. The
        // first frame of a fresh effect is often its heaviest; a reading with
        // a second of frames behind it is the effect's own.
        uint8_t frames;

        [[nodiscard]] bool settled() const { return frames >= 60; }
    };

    class Lamp
    {
    public:
        // `plain`: a start after repeated crashes. The lamp draws the plainest
        // effect with its own defaults, and what was chosen stays saved. Nor do
        // the carousel or the alarm bring another one until the next start:
        // theirs may be the one that crashes.
        void begin(bool plain = false);

        // Drives everything that is not rendering: button, storage, state.
        void tick(uint32_t nowMs);

        // Renders one frame if one is due. Separate from tick() so the caller
        // decides the order: the simulator and loop() both tick first, render last.
        void render(uint32_t nowMs);

        // --- state, callable from the button, the panel and MQTT ---
        void setPower(bool on);

        void togglePower() { setPower(!isOn()); }
        [[nodiscard]] bool isOn() const { return wantOn_.load(std::memory_order_relaxed); }

        void setBrightness(uint8_t percent);

        [[nodiscard]] uint8_t brightness() const { return brightnessPercent_; }

        // Persisted by the effect's id, not its catalogue position: the
        // position moves whenever an effect is added. A choice of the lamp's
        // own (`byOwner` false) is not persisted: the carousel would wear the
        // flash, and a reboot should bring back what the owner picked.
        void selectEffect(const core::EffectInfo* info, bool byOwner = true);

        // By display name, as MQTT and the simulator send it.
        bool selectEffect(const char* name);

        // Switches to the effect last chosen in that category since boot, or
        // its first one. Nothing happens for an empty category.
        void selectCategory(core::Category c);

        bool selectCategory(const char* name);

        // The next favourite; without any, the next effect in catalogue order
        // (core/Registry.h). Both wrap.
        void nextEffect();

        void prevEffect();

        // --- favourites and the carousel (core/Favourites.h) ---
        [[nodiscard]] core::Favourites favourites() const;

        // Marks the effect chosen last. False if there is no room.
        bool setFavourite(bool on);

        // Minutes between effects, 0 is off; brought to one of Carousel::kSteps.
        void setCarousel(int32_t minutes);
        [[nodiscard]] uint8_t carousel() const { return carouselMinutes_; }

        void setShuffle(bool on);
        [[nodiscard]] bool shuffle() const;

        // --- the night and the morning (core/Routine.h) ---
        // Fades out over the last part of `minutes` and switches off, 0 calls
        // it off. The saved brightness stays as it is.
        void sleep(uint8_t minutes) { routine_.sleep(minutes); }

        // Minutes until then, 0 when no timer runs.
        [[nodiscard]] uint8_t sleepLeft() const { return routine_.sleepLeft(); }

        // At night no brighter than this, whatever the slider says.
        void setQuietHours(const core::QuietHours& q);
        [[nodiscard]] core::QuietHours quietHours() const { return routine_.quietHours(); }
        [[nodiscard]] bool quiet() const { return routine_.quiet(); }

        // A dawn by the clock, also on a lamp that is off. It saves nothing and
        // goes at the first touch or command.
        void setAlarm(const core::Alarm& a);
        [[nodiscard]] core::Alarm alarm() const { return routine_.alarm(); }
        [[nodiscard]] bool dawn() const { return routine_.dawn(); }
        void stopDawn() { routine_.touch(); }

        // What was chosen last. The matrix catches up after the fade.
        [[nodiscard]] const core::EffectInfo* selectedEffect() const
        {
            return wantEffect_.load(std::memory_order_relaxed);
        }

        // What is on the matrix; its Params are what forEachParam() walks.
        // nullptr only before begin(). The dawn of the alarm and the matrix
        // check are guests there and do not count: this is then what the lamp
        // goes back to, without parameters.
        [[nodiscard]] const core::EffectInfo* effect() const
        {
            return guest_ || (info_ != nullptr && info_->category() == core::Category::System) ? selectedEffect() : info_;
        }

        // Runs the test frames (effects/Test.cpp) once through and returns to
        // the effect, on a lamp that is switched off too. Choosing an effect
        // or touching the switch ends it early. Safe from the sys context.
        void checkMatrix() { checking_.store(true, std::memory_order_relaxed); }

        // --- pictures of the first start (Guide.h), instead of the effect ---
        // From loop() only. They run at a brightness of their own and on a
        // lamp that is switched off; a touch takes them away.
        void guide(Scene scene, const char* a = nullptr, const char* b = nullptr);
        void endGuide() { guideOver_ = true; }
        [[nodiscard]] bool guiding() const { return guide_ != nullptr; }

        // True once after the pad was tapped five times: the owner asks for
        // the lamp's own network and password (net/Setup.cpp).
        bool consumeHelp();

        // The active effect's parameters; f may call setParam(). Nothing
        // outside this class holds a Param pointer.
        template <typename F>
        void forEachParam(F&& f) const
        {
            for (core::Param* p = hasParams() ? effect_->params() : nullptr; p != nullptr; p = p->next()) f(*p);
        }

        [[nodiscard]] bool hasParams() const { return effect_ != nullptr && !guest_ && effect_->params() != nullptr; }

        // Sets a parameter of the active effect by key, from text as MQTT and
        // the simulator send it: a number, or the readable form of a
        // composite kind (core::Param::parse). False if there is no such
        // parameter or the text does not parse.
        bool setParam(const char* key, const char* text);

        // The same for a Param handed out by forEachParam(). A Button is
        // pressed; a momentary kind (Button, spring Joystick) is neither
        // stored nor published.
        void setParam(core::Param& p, int16_t value);

        // --- the text slot (core/Env.h): one per lamp, not per effect ---
        // Stores and schedules the text for the next frame. From loop() only.
        void setText(const char* utf8);

        // The panel wrote the database itself (its Input binds to the key);
        // only flags the reload, so it is safe from the sys context.
        void textEdited() { textDirty_.store(true, std::memory_order_relaxed); }

        [[nodiscard]] const char* text() const { return text_; }

        // Time zone as the offset from UTC in minutes (hal/Clock.h). Safe from
        // the sys context: a database int and the clock's offset, nothing more.
        void setUtcOffset(int16_t minutes);

        [[nodiscard]] int16_t utcOffset() const;

        // The European Union's summer hour on top of it; as safe.
        void setSummerTime(bool eu);

        [[nodiscard]] bool summerTime() const;

        // --- the beacon (core/Beacon.h): the paired lamp and this one ---
        // Triple tap, the panel's button and cmd/beacon: greets the paired
        // lamp or, if this one is being called, answers. From any context.
        void pressBeacon() { beaconPressed_.store(true, std::memory_order_relaxed); }

        // What to tell the paired lamp, once; for net/Mqtt.cpp, which reports
        // back through beacon(). Both from loop() only.
        BeaconOut takeBeacon();
        [[nodiscard]] core::Beacon& beacon() { return beacon_; }

        void setStatus(Status s) { status_.store(s, std::memory_order_relaxed); }
        [[nodiscard]] Status status() const { return status_.load(std::memory_order_relaxed); }

        // Called with an effect's id right before it is built, in render() or
        // begin(): the module loader notes whom to blame for a crash.
        void onActivate(void (*callback)(uint32_t effectId)) { activating_ = callback; }

        // The quiet hours are the owner's word on how bright a night may be, for
        // whatever is shown past the effect's own brightness too.
        [[nodiscard]] uint8_t quietLimit(uint8_t percent) const;

        // Something is going on that a restart would spoil: the self-update waits.
        // After one the dawn would begin again for whoever has stopped it, a
        // lamp on the sleep timer comes back switched off (Keys.h), a countdown
        // and a call from the paired lamp are lost.
        [[nodiscard]] bool engaged() const;

        // The matrix is not free for another effect.
        [[nodiscard]] bool occupied() const;

        // When somebody last had a finger on the lamp; 0 if nobody yet.
        [[nodiscard]] uint32_t handledMs() const { return handledMs_; }

        // True once after any state change; the network publishes on it.
        bool consumeChanged();

        // True once after a new effect has actually been built in the arena.
        // selectEffect() only schedules the change; the panel needs the moment
        // the new Param list exists, which is after the fade-out.
        bool consumeActivated();

        [[nodiscard]] uint16_t fps() const { return fps_.load(std::memory_order_relaxed); }

        // Reset whenever another effect is built. Safe from the sys context.
        [[nodiscard]] RenderCost renderCost() const
        {
            const uint32_t packed = renderCost_.load(std::memory_order_relaxed);
            return {uint16_t(packed), uint16_t(packed >> 16), costFrames_.load(std::memory_order_relaxed)};
        }

        // Supply limit in mA, LED_CURRENT_LIMIT_MA by default. The simulator
        // toggles it to show the lamp with and without the limiter.
        void setCurrentLimit(uint16_t mA) { currentLimitMa_ = mA; }
        [[nodiscard]] uint16_t currentLimit() const { return currentLimitMa_; }

        // The strip index of every (x, y), row by row from the bottom-left -
        // for whoever needs to read the pixel buffer back in matrix order.
        [[nodiscard]] const uint16_t* indexMap() const { return indexMap_; }

        // A frame drawn from outside, for photographing the matrix against the
        // simulator (net/RawFrame.cpp, tools/camcal.py). While such frames keep
        // coming the matrix shows them: no effect, no fade, no status pixel,
        // and the supply limit still on, which protects the hardware. The bytes
        // reach the strip as they are, unless overrideBrightness() says to
        // treat the frame as an effect's, at that brightness, through the same
        // output stage. The effect is not rendered meanwhile and resumes where
        // it stopped. loop() context only: the frame is the render buffer.
        [[nodiscard]] core::Frame overrideFrame(uint32_t nowMs);
        void overrideBrightness(uint8_t percent);
        void endOverride();
        [[nodiscard]] bool overriding() const { return overriding_; }

    private:
        enum class Transition : uint8_t { None, FadingOut, FadingIn };

        core::Frame frameOf();

        void activate(const core::EffectInfo* info, bool plain = false);

        // Render side: picks up a changed wantOn_/wantEffect_, or a dawn that
        // comes before both, and starts the fade.
        void syncRequests();

        void startTransition(Transition t)
        {
            transition_ = t;
            transitionMs_ = 0;
        }

        void handle(hal::Gesture g, uint32_t nowMs);

        void turnCarousel(uint32_t nowMs);

        void tickBeacon(uint32_t nowMs);

        // How bright the beacon is on a lamp that is off or dimmer than it.
        [[nodiscard]] uint8_t beaconPercent() const;

        // The fade's share of the light in this frame, 255 when there is none;
        // 0 is black, and what is to be built for the next frame has been.
        uint8_t stepTransition(uint16_t dtMs);

        // The sleep timer: its end, and what the database knows of it.
        void stepRoutine(uint32_t nowMs, uint16_t dtMs);

        // Writes kNight: the quiet hours and the mark of a running sleep timer.
        void saveNight();

        // Whether the corner pixel may light now.
        bool showsStatus(uint16_t dtMs);

        void drawStatus(core::Frame& f, uint32_t nowMs, uint8_t brightness);

        // Draws the guide; false when there is none and the effect is due.
        bool renderGuide(core::Frame& f, uint16_t dtMs);

        void markChanged() { changed_ = true; }

        void noteRenderCost(uint32_t us);
        void countFrame(uint32_t nowMs);

        void resetRenderCost();

        // Copies the stored text into text_ and tells the effects (core::Env).
        void loadText();

        static constexpr uint16_t kPixelCount = MATRIX_WIDTH * MATRIX_HEIGHT;
        static constexpr uint16_t kFrameIntervalMs = 1000 / 60;
        static constexpr uint16_t kMaxStepMs = 100;
        static constexpr uint16_t kTransitionMs = 300;
        // What the status pixel is shown at when the lamp is dark.
        static constexpr uint8_t kStatusMinBrightness = 24;
        // How long a switched-off lamp goes on showing a trouble: long enough to
        // look at it and see, not all night in a bedroom.
        static constexpr uint32_t kDarkStatusMs = 10 * 60000UL;
        // One round of effects/Test.cpp.
        static constexpr uint16_t kMatrixTestMs = 24000;
        // The pictures of the first start have to be read, and not to blind:
        // the lamp's own brightness within these percents.
        static constexpr uint8_t kGuideMin = 15;
        static constexpr uint8_t kGuideMax = 40;
        // What holding the pad on a dark lamp switches on.
        static constexpr uint8_t kNightPercent = 5;
        // Holding the pad sweeps 0→100 in about three seconds.
        static constexpr uint16_t kHoldStepMs = 30;
        // An override that stops arriving gives the lamp back on its own: a
        // calibration script that dies must not leave a test pattern lit.
        static constexpr uint16_t kOverrideHoldMs = 15000;

        CRGB pixels_[kPixelCount] = {};
        uint16_t indexMap_[kPixelCount] = {};
        core::Geometry geometry_{};

        // The active effect is built here, never on the heap.
        alignas(8) uint8_t arena_[EFFECT_ARENA_SIZE] = {};
        // --- written by the setters, read by render() ---
        // load/store only - see Mailbox.h
        std::atomic<bool> wantOn_{true};
        std::atomic<const core::EffectInfo*> wantEffect_{nullptr};
        // Per category, for selectCategory(); RAM only, starts empty at boot.
        std::atomic<const core::EffectInfo*> lastInCategory_[core::kCategoryCount] = {};
        std::atomic<uint8_t> brightnessScaled_{0}; // both set by begin(), together
        std::atomic<Status> status_{Status::Ok};
        std::atomic<bool> checking_{false};
        uint8_t brightnessPercent_ = 0;
        uint16_t currentLimitMa_ = LED_CURRENT_LIMIT_MA;
        bool changed_ = false;
        uint32_t handledMs_ = 0;
        int8_t holdDirection_ = 1;
        bool holdIgnored_ = false; // it called the dawn off and does no more
        uint32_t lastHoldStepMs_ = 0;
        std::atomic<bool> beaconPressed_{false};
        core::Beacon beacon_; // loop() only, like the three after it
        BeaconOut beaconOut_ = BeaconOut::None;
        bool calling_ = false; // beacon_.calling() as the panel and MQTT know it
        bool holdAnswered_ = false; // this hold was the answer, not a dimmer
        core::Carousel carousel_; // tick() only
        uint8_t carouselMinutes_ = 0;
        std::atomic<bool> ownerBusy_{false}; // picked or tuned an effect: count anew

        // --- owned by render() ---
        // The active effect and its Param list live in the arena and are rebuilt
        // by activate(); every walk of the list from the network side goes
        // through forEachParam()/setParam().
        void (*activating_)(uint32_t) = nullptr;
        core::Effect* effect_ = nullptr;
        const core::EffectInfo* info_ = nullptr;
        const core::EffectInfo* pending_ = nullptr; // activated once the fade-out ends
        bool guest_ = false; // the effect was built for the dawn of the alarm
        bool litOn_ = true; // what the matrix shows; follows wantOn_ through a fade
        Transition transition_ = Transition::None;
        uint16_t transitionMs_ = 0;
        // The last frame was black and nobody waits for the next: the moment
        // for a flash write, which stops the picture (hal::Storage::tick).
        bool dark_ = false;
        bool plain_ = false; // see begin()
        std::atomic<bool> activated_{false};
        bool help_ = false; // written by tick()
        std::atomic<uint16_t> fps_{0};

        // The text effects read, through core::env(). Rewritten only by
        // loadText() in tick(), which runs in loop() like render(): a frame
        // never sees half an edit. Static, not a String: 65 bytes, no heap.
        char text_[core::kTextMax + 1] = {};
        std::atomic<bool> textDirty_{false};

        core::Routine routine_;
        uint8_t sleepShown_ = 0; // sleepLeft() as last published
        uint32_t troubleMs_ = 0; // since the status was last Ok, up to kDarkStatusMs

        // In this order the small ones fill the gaps: this object is static RAM.
        bool overriding_ = false;
        bool guideOver_ = false;
        std::unique_ptr<Guide> guide_;
        uint32_t overrideAtMs_ = 0;
        uint16_t checkMs_ = 0;
        uint8_t overrideBrightness_ = 0; // 0: bytes as sent

        uint32_t lastRenderMs_ = 0;
        uint32_t fpsWindowMs_ = 0;
        uint16_t fpsCounter_ = 0;

        // --- render() timing, owned by render(); see RenderCost ---
        uint32_t costAvgQ4_ = 0; // average in 1/16 us
        uint16_t costMaxNow_ = 0; // this fps window
        uint16_t costMaxPrev_ = 0; // the one before
        std::atomic<uint8_t> costFrames_{0};
        // Average and max in one word, so a reader never pairs two frames.
        std::atomic<uint32_t> renderCost_{0};
    };

    Lamp& lamp();
}
