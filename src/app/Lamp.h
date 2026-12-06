#pragma once
// The lamp itself: what is on the matrix, how bright, and what changed.
//
// This is the only place that knows about all three of core, hal and the
// effect catalogue. Effects stay ignorant of it; the network layer drives it
// through the setters and watches it through consumeChanged().
//
// render() runs from loop() while the setters are called from loop(), from
// the panel's WebSocket callback and from the MQTT client - the latter two in
// the SDK's sys context, which preempts loop(). There is no lock between
// them. The setters never touch the transition: they store what the owner
// wants (wantOn_, wantEffect_, single atomic words), and render() compares
// that with what is on the matrix at the start of every frame and drives the
// fade itself.

#include <stdint.h>

#include <atomic>

#include "core/Env.h"
#include "core/Frame.h"
#include "core/Matrix.h"
#include "core/Registry.h"
#include "hal/Button.h"

namespace app
{
    // What the corner pixel tells the owner. Anything but Ok is drawn over the
    // effect so the lamp can be diagnosed without opening the case.
    enum class Status : uint8_t { Ok, AccessPoint, NoWifi, NoBroker, Updating };

    class Lamp
    {
    public:
        void begin();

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
        // position moves whenever an effect is added.
        void selectEffect(const core::EffectInfo* info);

        // By display name, as MQTT and the simulator send it.
        bool selectEffect(const char* name);

        // Switches to the effect last chosen in that category since boot, or
        // its first one. Nothing happens for an empty category.
        void selectCategory(core::Category c);

        bool selectCategory(const char* name);

        // Neighbours in catalogue order (core/Registry.h), wrapping.
        void nextEffect();

        void prevEffect();

        // What the owner chose last. The matrix catches up after the fade.
        [[nodiscard]] const core::EffectInfo* selectedEffect() const
        {
            return wantEffect_.load(std::memory_order_relaxed);
        }

        // What is on the matrix; its Params are what forEachParam() walks.
        // nullptr only before begin().
        [[nodiscard]] const core::EffectInfo* effect() const { return info_; }

        // The active effect's parameters; f may call setParam(). Nothing
        // outside this class holds a Param pointer.
        template <typename F>
        void forEachParam(F&& f) const
        {
            for (core::Param* p = effect_ ? effect_->params() : nullptr; p != nullptr; p = p->next()) f(*p);
        }

        [[nodiscard]] bool hasParams() const { return effect_ != nullptr && effect_->params() != nullptr; }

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

        // Time zone index (hal/Clock.h). From loop() only.
        void setTimeZone(uint8_t zone);

        void setStatus(Status s) { status_.store(s, std::memory_order_relaxed); }
        [[nodiscard]] Status status() const { return status_.load(std::memory_order_relaxed); }

        // True once after any state change; the network publishes on it.
        bool consumeChanged();

        // True once after a new effect has actually been built in the arena.
        // selectEffect() only schedules the change; the panel needs the moment
        // the new Param list exists, which is after the fade-out.
        bool consumeActivated();

        [[nodiscard]] uint16_t fps() const { return fps_.load(std::memory_order_relaxed); }

        // Supply limit in mA, LED_CURRENT_LIMIT_MA by default. The simulator
        // toggles it to show the lamp with and without the limiter.
        void setCurrentLimit(uint16_t mA) { currentLimitMa_ = mA; }
        [[nodiscard]] uint16_t currentLimit() const { return currentLimitMa_; }

        // The strip index of every (x, y), row by row from the bottom-left -
        // for whoever needs to read the pixel buffer back in matrix order.
        [[nodiscard]] const uint16_t* indexMap() const { return indexMap_; }

    private:
        enum class Transition : uint8_t { None, FadingOut, FadingIn };

        core::Frame frameOf();

        void activate(const core::EffectInfo* info);

        // Render side: picks up a changed wantOn_/wantEffect_ and starts the fade.
        void syncRequests();

        void startTransition(Transition t)
        {
            transition_ = t;
            transitionMs_ = 0;
        }

        void handle(hal::Gesture g, uint32_t nowMs);

        void applyTransition(uint16_t dtMs, uint8_t& brightnessOut);

        void drawStatus(core::Frame& f, uint32_t nowMs, uint8_t brightness);

        void markChanged() { changed_ = true; }

        // Copies the stored text into text_ and tells the effects (core::Env).
        void loadText();

        static constexpr uint16_t kPixelCount = MATRIX_WIDTH * MATRIX_HEIGHT;
        static constexpr uint16_t kFrameIntervalMs = 1000 / 60;
        static constexpr uint16_t kMaxStepMs = 100;
        static constexpr uint16_t kTransitionMs = 300;
        // What the status pixel is shown at when the lamp is dark.
        static constexpr uint8_t kStatusMinBrightness = 24;
        // Holding the pad sweeps 0→100 in about three seconds.
        static constexpr uint16_t kHoldStepMs = 30;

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
        uint8_t brightnessPercent_ = 0;
        uint16_t currentLimitMa_ = LED_CURRENT_LIMIT_MA;
        bool changed_ = false;
        int8_t holdDirection_ = 1;
        uint32_t lastHoldStepMs_ = 0;

        // --- owned by render() ---
        // The active effect and its Param list live in the arena and are rebuilt
        // by activate(); every walk of the list from the network side goes
        // through forEachParam()/setParam().
        core::Effect* effect_ = nullptr;
        const core::EffectInfo* info_ = nullptr;
        const core::EffectInfo* pending_ = nullptr; // activated once the fade-out ends
        bool litOn_ = true; // what the matrix shows; follows wantOn_ through a fade
        Transition transition_ = Transition::None;
        uint16_t transitionMs_ = 0;
        std::atomic<bool> activated_{false};
        std::atomic<uint16_t> fps_{0};

        // The text effects read, through core::env(). Rewritten only by
        // loadText() in tick(), which runs in loop() like render(): a frame
        // never sees half an edit. Static, not a String: 65 bytes, no heap.
        char text_[core::kTextMax + 1] = {};
        std::atomic<bool> textDirty_{false};

        uint32_t lastRenderMs_ = 0;
        uint32_t fpsWindowMs_ = 0;
        uint16_t fpsCounter_ = 0;
    };

    Lamp& lamp();
}
