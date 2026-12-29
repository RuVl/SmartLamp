#include "Lamp.h"

#include <alloca.h>
#include <string.h>

#include <algorithm>
#include <new>

#include "Defaults.h"
#include "Keys.h"
#include "Start.h"
#include "core/PostFX.h"
#include "hal/Clock.h"
#include "hal/LedDriver.h"
#include "hal/Storage.h"

namespace app
{
    void Lamp::begin(bool plain)
    {
        geometry_ = core::Geometry{
            MATRIX_WIDTH, MATRIX_HEIGHT,
            core::MatrixType::Serpentine,
            core::Corner::BottomLeft,
            core::Direction::Right
        };
        core::buildIndexMap(indexMap_, geometry_);

        // The strip first: it still shows whatever it latched before the reset
        // and the bootloader's traffic on the data pin, and mounting the
        // filesystem takes long enough for that to be visible.
        hal::ledDriver().begin(pixels_, kPixelCount);
        hal::storage().begin();
        refreshDefaults();
        hal::button().begin();

        hal::storage().initInt(app::keys::kPower, 1);
        hal::storage().initInt(app::keys::kBrightness, 50);
        const int32_t night = hal::storage().getInt(app::keys::kNight, int32_t(core::QuietHours{}.pack()));
        if ((night & app::keys::kNightAsleep) != 0)
        {
            // The power went while the lamp was putting somebody to sleep.
            hal::storage().setInt(app::keys::kNight, night & ~app::keys::kNightAsleep);
            hal::storage().setInt(app::keys::kPower, 0);
        }
        wantOn_ = hal::storage().getInt(app::keys::kPower, 1) != 0;
        // Not through setBrightness(): it skips a value equal to the current
        // one, and the scaled value must be computed regardless.
        brightnessPercent_ = uint8_t(hal::storage().getInt(app::keys::kBrightness, 50));
        if (brightnessPercent_ == 0) // saved by a firmware that allowed it
        {
            brightnessPercent_ = 1;
            hal::storage().setInt(app::keys::kBrightness, 1);
        }
        brightnessScaled_.store(core::gammaCorrect(brightnessPercent_), std::memory_order_relaxed);

        // The key holds the effect's id. An effect removed from the firmware
        // (or the catalogue position older firmware stored) matches nothing,
        // and the lamp comes up on the fallback instead of a random neighbour.
        // The text slot and the clock come before the first effect, which may
        // read either in its begin().
        if (hal::storage().getString(app::keys::kText, nullptr) == nullptr)
        {
            // Through text_: the default lives in flash, and the database
            // reads its argument byte by byte.
            FSTR("Привет!").copyTo(text_, sizeof(text_));
            hal::storage().setString(app::keys::kText, text_);
        }
        loadText();
        carouselMinutes_ = core::Carousel::allowed(hal::storage().getInt(app::keys::kCarousel, 0));
        // Moscow was index 1 and is UTC+3: UTC hours = index + 2. Only on the
        // first boot of this firmware; afterwards the new key exists.
        const int32_t legacyZone = hal::storage().getInt(app::keys::kTimeZoneLegacy, -1);
        hal::storage().initInt(app::keys::kUtcOffset, legacyZone >= 0 && legacyZone <= 10
                                                          ? (legacyZone + 2) * 60
                                                          : hal::kUtcDefaultMinutes);
        hal::wallClock().begin(utcOffset());
        hal::storage().initInt(app::keys::kSummerTime, 0);
        hal::wallClock().setSummerTime(summerTime());
        hal::wallClock().now(core::envWritable().clock);

        const uint32_t saved = uint32_t(hal::storage().getInt(app::keys::kEffect, 0));
        const core::EffectInfo* info = startingEffect(saved, plain);
        plain_ = plain;
        // Nobody chose a fallback, so it is not saved: the owner's effect may be
        // a module that is switched off, and is to come back with it.
        if (plain || info == nullptr || info->id() != saved) wantEffect_ = info;
        else selectEffect(info);

        // No render task exists yet, so the render side is set up directly: the
        // lamp comes back exactly as it was left and fades in without waiting
        // for WiFi.
        activate(wantEffect_, plain);
        litOn_ = wantOn_;
        startTransition(Transition::FadingIn);
        routine_.begin(core::QuietHours::of(uint32_t(night)),
                       core::Alarm::of(uint32_t(hal::storage().getInt(app::keys::kAlarm, int32_t(core::Alarm{}.pack())))), plain);
        changed_ = true;
    }

    void Lamp::tick(uint32_t nowMs)
    {
        handle(hal::button().poll(), nowMs);
        tickBeacon(nowMs);
        if (textDirty_.load(std::memory_order_relaxed))
        {
            textDirty_.store(false, std::memory_order_relaxed);
            loadText();
        }
        turnCarousel(nowMs);
        // Not when it is just being switched on: the light must not wait.
        hal::storage().tick(dark_ && isOn() == litOn_);
    }

    void Lamp::loadText()
    {
        const char* stored = hal::storage().getString(app::keys::kText, "");
        const size_t n = core::copyUtf8(text_, sizeof(text_), stored);
        // Longer than the slot: what the effects show is what the panel shows
        // after a reload, not a tail that silently goes nowhere.
        if (stored[n] != 0) hal::storage().setString(app::keys::kText, text_);
        core::Env& env = core::envWritable();
        env.text = text_;
        ++env.textVersion;
    }

    void Lamp::setText(const char* utf8)
    {
        hal::storage().setString(app::keys::kText, utf8 != nullptr ? utf8 : "");
        textDirty_.store(true, std::memory_order_relaxed);
    }

    int16_t Lamp::utcOffset() const
    {
        const int32_t minutes = hal::storage().getInt(app::keys::kUtcOffset, hal::kUtcDefaultMinutes);
        return int16_t(hal::validUtcOffset(minutes) ? minutes : hal::kUtcDefaultMinutes);
    }

    void Lamp::setUtcOffset(int16_t minutes)
    {
        if (!hal::validUtcOffset(minutes)) return;
        hal::storage().setInt(app::keys::kUtcOffset, minutes);
        hal::wallClock().setUtcOffset(minutes);
    }

    bool Lamp::summerTime() const { return hal::storage().getInt(app::keys::kSummerTime, 0) != 0; }

    void Lamp::setSummerTime(bool eu)
    {
        hal::storage().setInt(app::keys::kSummerTime, eu ? 1 : 0);
        hal::wallClock().setSummerTime(eu);
    }

    void Lamp::render(uint32_t nowMs)
    {
        const uint32_t elapsed = nowMs - lastRenderMs_;
        if (elapsed < kFrameIntervalMs) return;
        lastRenderMs_ = nowMs;

        if (overriding_ && nowMs - overrideAtMs_ < kOverrideHoldMs)
        {
            const bool bytes = overrideBrightness_ == 0;
            hal::ledDriver().show(core::limitBrightness(pixels_, kPixelCount, bytes ? 255 : overrideBrightness_, currentLimitMa_),
                                  bytes ? hal::Output::Bytes : hal::Output::Light);
            countFrame(nowMs);
            return;
        }
        endOverride();

        // A stall (flash write, WiFi association) can hold the loop for
        // hundreds of ms. Handing that to an effect as one step makes physics
        // jump and particles tunnel; past 100 ms the animation simply pauses.
        // Effects still survive 1000 ms steps - the smoke test feeds them -
        // but they never get one here.
        const uint16_t dtMs = uint16_t(elapsed > kMaxStepMs ? kMaxStepMs : elapsed);
        core::Frame frame = frameOf();

        if (renderGuide(frame, dtMs))
        {
            const uint8_t percent = std::min(kGuideMax, std::max(kGuideMin, brightnessPercent_));
            hal::ledDriver().show(core::limitBrightness(pixels_, kPixelCount, core::gammaCorrect(percent), currentLimitMa_),
                                  hal::Output::Light);
            dark_ = false;
            countFrame(nowMs);
            return;
        }

        if (checking_.load(std::memory_order_relaxed))
        {
            checkMs_ = uint16_t(checkMs_ + dtMs);
            if (checkMs_ >= kMatrixTestMs) checking_.store(false, std::memory_order_relaxed);
        }
        else
        {
            checkMs_ = 0;
        }

        syncRequests();
        hal::wallClock().now(core::envWritable().clock);

        stepRoutine(nowMs, dtMs);

        // Keep drawing while fading out, so switching off is a fade, not a cut.
        const bool drawing = litOn_ || transition_ == Transition::FadingOut;
        if (drawing && effect_ != nullptr)
        {
            core::Clock& clock = core::envWritable().clock;
            const core::Clock real = clock;
            if (guest_) clock = routine_.dawnClock();
            const uint32_t startUs = hal::micros();
            effect_->render(frame, dtMs);
            // The dawn's cost would be put down to the owner's effect.
            if (!guest_) noteRenderCost(hal::micros() - startUs);
            clock = real;
        }
        else
        {
            frame.clear();
        }

        // In 1/256 of a step until the very end: a slow fade needs them.
        const uint32_t light = routine_.light(brightnessScaled_.load(std::memory_order_relaxed), guest_);
        const uint8_t share = stepTransition(dtMs);
        const auto level = uint16_t(light * (share + 1u) >> 8);
        uint8_t brightness = uint8_t(level >> 8);
        dark_ = share == 0 && !beacon_.active();

        CRGB* effectsOwn = nullptr;
        if (beacon_.active())
        {
            // An effect that builds on its previous frame must not find the
            // beacon in it, so its own frame is put back after the output. On
            // the stack: 768 bytes of the 2 KB that loop() never uses
            // (docs/memory.md), and the effect's render() has returned.
            if (drawing)
            {
                effectsOwn = static_cast<CRGB*>(alloca(sizeof(pixels_)));
                memcpy(static_cast<void*>(effectsOwn), pixels_, sizeof(pixels_));
            }
            // A dark lamp glows too. An effect dimmer than that is scaled down
            // by as much as the frame's brightness goes up.
            const uint8_t shown = std::max(brightness, core::gammaCorrect(beaconPercent()));
            beacon_.draw(frame, nowMs, uint8_t(brightness * 255u / shown));
            brightness = shown;
        }

        if (showsStatus(dtMs))
        {
            // A dark lamp still has to show that it is waiting for WiFi. A lit
            // one keeps its own brightness - the floor used to lift the whole
            // frame, so a lamp at 5 % ran at 20 % until the broker answered,
            // then dropped - and the pixel is boosted instead. Zero covers the
            // lamp switched off, switched on at 0 % and the last frame of a
            // fade alike: nothing else is visible, so the frame is cleared and
            // only the pixel shows.
            if (brightness == 0)
            {
                frame.clear();
                brightness = kStatusMinBrightness;
            }
            drawStatus(frame, nowMs, brightness);
        }

        // Effects draw at full range; the supply limit is applied here, once, to the finished frame.
        const uint8_t allowed = core::limitBrightness(pixels_, kPixelCount, brightness, currentLimitMa_);
        const bool asked = allowed == uint8_t(level >> 8); // neither limited nor lifted for the pixel or the beacon
        hal::ledDriver().show(allowed, hal::Output::Light, asked ? uint8_t(level) : uint8_t(0));
        if (effectsOwn != nullptr) memcpy(static_cast<void*>(pixels_), effectsOwn, sizeof(pixels_));
        countFrame(nowMs);
    }

    void Lamp::guide(Scene scene, const char* a, const char* b)
    {
        if (guide_ == nullptr) guide_.reset(new (std::nothrow) Guide());
        if (guide_ == nullptr) return; // the page on the phone says the same
        guideOver_ = false;
        guide_->show(scene, a, b);
    }

    bool Lamp::renderGuide(core::Frame& f, uint16_t dtMs)
    {
        if (guide_ == nullptr) return false;
        if (!guideOver_ && guide_->render(f, dtMs)) return true;

        guide_.reset();
        f.clear();
        // Whatever was asked for meanwhile is taken up here, in the dark: a
        // change left pending by the fade the guide cut short would otherwise
        // wait for the end of a fade-out that never comes.
        if (pending_ != nullptr) activate(pending_);
        pending_ = nullptr;
        litOn_ = isOn();
        startTransition(litOn_ ? Transition::FadingIn : Transition::None);
        return false;
    }

    bool Lamp::consumeHelp()
    {
        const bool was = help_;
        help_ = false;
        return was;
    }

    void Lamp::countFrame(uint32_t nowMs)
    {
        ++fpsCounter_;
        if (nowMs - fpsWindowMs_ >= 1000)
        {
            fps_ = fpsCounter_;
            fpsCounter_ = 0;
            fpsWindowMs_ = nowMs;
            costMaxPrev_ = costMaxNow_;
            costMaxNow_ = 0;
        }
    }

    void Lamp::overrideBrightness(uint8_t percent)
    {
        // 0 is the marker for "bytes as sent", so a frame at 0 % is a dark one.
        if (percent == 0) frameOf().clear();
        overrideBrightness_ = percent == 0 ? 0 : core::gammaCorrect(percent);
    }

    void Lamp::endOverride()
    {
        if (!overriding_) return;
        overriding_ = false;
        // The override drew into the effect's own frame; an effect that builds
        // on its previous one would carry the test pattern along for seconds.
        frameOf().clear();
    }

    core::Frame Lamp::overrideFrame(uint32_t nowMs)
    {
        overriding_ = true;
        overrideAtMs_ = nowMs;
        overrideBrightness_ = 0;
        return frameOf();
    }

    void Lamp::noteRenderCost(uint32_t us)
    {
        const uint16_t sample = uint16_t(us > 0xFFFF ? 0xFFFF : us);
        // avg += (sample - avg) / 16, in 1/16 us so no precision is lost. A
        // fresh effect starts from its first frame rather than from zero.
        const uint8_t frames = costFrames_.load(std::memory_order_relaxed);
        costAvgQ4_ = frames == 0 ? uint32_t(sample) << 4 : costAvgQ4_ - (costAvgQ4_ >> 4) + sample;
        if (frames < 255) costFrames_.store(uint8_t(frames + 1), std::memory_order_relaxed);
        if (sample > costMaxNow_) costMaxNow_ = sample;

        const uint32_t avg = (costAvgQ4_ + 8) >> 4;
        const uint32_t max = std::max(costMaxNow_, costMaxPrev_);
        renderCost_.store(avg | (max << 16), std::memory_order_relaxed);
    }

    void Lamp::resetRenderCost()
    {
        costAvgQ4_ = 0;
        costMaxNow_ = 0;
        costMaxPrev_ = 0;
        costFrames_.store(0, std::memory_order_relaxed);
        renderCost_.store(0, std::memory_order_relaxed);
    }

    core::Frame Lamp::frameOf()
    {
        return core::Frame(pixels_, indexMap_, geometry_);
    }

    void Lamp::drawStatus(core::Frame& f, uint32_t nowMs, uint8_t brightness)
    {
        // Top-left pixel, breathing slowly so it reads as "state", not "stuck".
        // The eye is logarithmic: a linear 96..255 swing looks like a steady
        // light, so the wave goes through a gamma curve and nearly to black.
        const uint8_t phase = uint8_t((nowMs / 8) & 0xFF);
        const uint8_t breath = uint8_t(8 + scale8(dim8_video(cubicwave8(phase)), 247));

        CRGB c;
        switch (status())
        {
        case Status::AccessPoint: c = CRGB(0, 0, breath);
            break; // blue
        case Status::NoWifi: c = CRGB(breath, uint8_t(breath / 3), 0);
            break; // amber
        case Status::NoBroker: c = CRGB(breath, 0, breath);
            break; // magenta
        case Status::Updating: c = CRGB(breath, breath, breath);
            break; // white
        default: return;
        }
        // Below the floor the pixel makes up the difference itself, as far as
        // 255 allows.
        if (brightness < kStatusMinBrightness)
        {
            const uint16_t gain = uint16_t(kStatusMinBrightness * 256u / (brightness ? brightness : 1));
            auto boost = [gain](uint8_t v) { return uint8_t(std::min<uint32_t>(255, uint32_t(v) * gain / 256)); };
            c = CRGB(boost(c.r), boost(c.g), boost(c.b));
        }
        f.at(0, uint8_t(f.height() - 1)) = c;
    }

    void Lamp::syncRequests()
    {
        const core::EffectInfo* check =
            checking_.load(std::memory_order_relaxed) ? core::Registry::service(core::fnv1a("Тест")) : nullptr;
        // Somebody has just asked for the check; the dawn waits its 24 s.
        const bool dawn = check == nullptr && routine_.dawn();
        const bool wantOn = check != nullptr || dawn || wantOn_.load(std::memory_order_relaxed);
        const core::EffectInfo* wantEffect = check != nullptr ? check : wantEffect_.load(std::memory_order_relaxed);
        if (dawn)
            if (const core::EffectInfo* sunrise = core::Registry::byId(core::Routine::kDawnEffect); sunrise != nullptr)
                wantEffect = sunrise;
        const auto shown = [&] { return wantEffect == nullptr || (wantEffect == info_ && dawn == guest_); };

        // A dark lamp changes effect silently, and before it lights up: the
        // old one must not flash in between.
        if (!litOn_ && transition_ == Transition::None && !shown())
        {
            pending_ = nullptr;
            activate(wantEffect);
        }

        if (wantOn != litOn_)
        {
            litOn_ = wantOn;
            if (wantOn)
            {
                // Switched on with a change still pending: the matrix is dark
                // or nearly so, and the fade-in starts from black anyway, so
                // the new effect is built right here.
                if (pending_ != nullptr)
                {
                    activate(pending_);
                    pending_ = nullptr;
                }
                startTransition(Transition::FadingIn);
            }
            else if (transition_ != Transition::FadingOut)
            {
                // A fade-out already running (for an effect change) carries on;
                // restarting it would flash the lamp back up first.
                startTransition(Transition::FadingOut);
            }
        }

        if (shown())
        {
            pending_ = nullptr; // back to the current one: the change is off
            return;
        }
        if (wantEffect == pending_) return;

        // A lit lamp fades out first and activate()s at the bottom of the
        // fade. A second request during the fade-out just replaces pending_ -
        // the fade is not restarted.
        pending_ = wantEffect;
        if (transition_ != Transition::FadingOut) startTransition(Transition::FadingOut);
    }

    bool Lamp::showsStatus(uint16_t dtMs)
    {
        const Status s = status();
        // From the first trouble on: one that turns into another (no WiFi, then
        // the access point, then no WiFi again) must not light up anew each time.
        if (s == Status::Ok) troubleMs_ = 0;
        else if (troubleMs_ < kDarkStatusMs) troubleMs_ += dtMs;

        if (s == Status::Ok) return false;
        if (s == Status::Updating) return true; // do not unplug it now
        // At night, and while the lamp puts somebody to sleep, the pixel would
        // be the brightest thing in the room.
        if (routine_.quiet() || routine_.fading() || guest_) return false;
        return isOn() || troubleMs_ < kDarkStatusMs;
    }

    void Lamp::saveNight()
    {
        // Again if they were changed meanwhile: render() writes them too, and
        // an older word must not be the last one in the database.
        int32_t word;
        do
        {
            word = int32_t(routine_.quietHours().pack());
            hal::storage().setInt(app::keys::kNight, routine_.sleepLeft() != 0 ? word | app::keys::kNightAsleep : word);
        }
        while (word != int32_t(routine_.quietHours().pack()));
    }

    void Lamp::setQuietHours(const core::QuietHours& q)
    {
        routine_.setQuiet(q);
        saveNight();
        markChanged();
    }

    void Lamp::setAlarm(const core::Alarm& a)
    {
        routine_.setAlarm(a);
        hal::storage().setInt(app::keys::kAlarm, int32_t(a.pack()));
        markChanged();
    }

    void Lamp::stepRoutine(uint32_t nowMs, uint16_t dtMs)
    {
        const bool ranOut = routine_.step(nowMs, dtMs, core::env().clock, isOn(), transition_ == Transition::FadingOut);
        if (ranOut && isOn())
        {
            wantOn_.store(false, std::memory_order_relaxed);
            hal::storage().setInt(app::keys::kPower, 0);
            // Dark already: no fade on top. The dawn, if it has begun, goes on.
            if (!routine_.dawn())
            {
                litOn_ = false;
                transition_ = Transition::None;
            }
        }

        const uint8_t left = routine_.sleepLeft();
        if (left == sleepShown_) return;
        if ((left == 0) != (sleepShown_ == 0)) saveNight();
        sleepShown_ = left;
        markChanged(); // subscribers see the minutes run down
    }

    uint8_t Lamp::stepTransition(uint16_t dtMs)
    {
        if (transition_ == Transition::None) return litOn_ ? 255 : 0;

        transitionMs_ = uint16_t(transitionMs_ + dtMs);
        const uint16_t clamped = transitionMs_ > kTransitionMs ? kTransitionMs : transitionMs_;
        const uint8_t progress = uint8_t((uint32_t(clamped) * 255) / kTransitionMs);

        if (transition_ == Transition::FadingOut)
        {
            // dim8_video squares the factor: linear in light is not linear to
            // the eye, which sees a plain 255→0 ramp as "nothing, then a cut".
            if (transitionMs_ >= kTransitionMs)
            {
                // Only now is the old effect destroyed and the new one built, so
                // a single arena is enough for a visually clean change.
                if (pending_ != nullptr)
                {
                    activate(pending_);
                    pending_ = nullptr;
                }
                startTransition(litOn_ ? Transition::FadingIn : Transition::None);
            }
            return dim8_video(uint8_t(255 - progress));
        }
        if (transitionMs_ >= kTransitionMs) transition_ = Transition::None;
        return dim8_video(progress);
    }

    void Lamp::activate(const core::EffectInfo* info, bool plain)
    {
        if (info == nullptr) return;

        if (effect_ != nullptr) effect_->~Effect();
        effect_ = nullptr;

        info_ = info;
        guest_ = routine_.dawn() && info->category() != core::Category::System; // not the matrix check
        resetRenderCost();
        if (activating_ != nullptr) activating_(info->id());
        core::Effect* fresh = info->construct(arena_);
        const uint32_t id = info->id();
        const bool byDawn = guest_ && id == core::Routine::kDawnEffect;
        if (byDawn) routine_.dress(fresh->params()); // and nothing from the database, or into it
        for (core::Param* p = byDawn ? nullptr : fresh->params(); p != nullptr; p = p->next())
        {
            // A momentary kind starts from its declaration every time; it
            // never gets a database key, so the panel binds nothing to one.
            if (!p->persisted()) continue;
            const uint32_t key = hal::paramKey(id, p->key());
            hal::storage().initInt(key, p->def());
            // A value may be what the effect crashes on.
            if (!plain) p->set(int16_t(hal::storage().getInt(key, p->def())));
        }

        core::Frame f = frameOf();
        f.clear();
        fresh->begin(f);
        effect_ = fresh;
        activated_ = true;
        // The state published at selectEffect() still named the old effect and
        // its parameters - the swap happens only now, at the bottom of the fade.
        markChanged();
    }

    bool Lamp::setParam(const char* key, const char* text)
    {
        if (!hasParams()) return false;
        for (core::Param* p = effect_->params(); p != nullptr; p = p->next())
        {
            if (!p->key().equals(key)) continue;
            int16_t value = 0;
            if (!p->parse(text, value)) return false;
            setParam(*p, value);
            return true;
        }
        return false;
    }

    void Lamp::setParam(core::Param& p, int16_t value)
    {
        routine_.touch();
        if (info_ == nullptr || !p.set(value)) return;
        // A press or a spring stick is an event: nothing to restore after a
        // reboot, and a state publish per joystick move would flood MQTT.
        if (!p.persisted()) return;
        hal::storage().setInt(hal::paramKey(info_->id(), p.key()), p.get());
        ownerBusy_.store(true, std::memory_order_relaxed);
        markChanged();
    }

    void Lamp::selectEffect(const core::EffectInfo* info, bool byOwner)
    {
        if (info == nullptr) return;

        if (byOwner)
        {
            routine_.touch(); // the carousel's turn says nothing about a person
            // The id is a hash and may not fit a positive int32; the database
            // keeps the bits, and the cast back in begin() restores them.
            hal::storage().setInt(app::keys::kEffect, int32_t(info->id()));
            hal::storage().saveSoon();
            ownerBusy_.store(true, std::memory_order_relaxed);
        }
        lastInCategory_[uint8_t(info->category())].store(info, std::memory_order_relaxed);
        markChanged();
        wantEffect_.store(info, std::memory_order_relaxed);
        checking_.store(false, std::memory_order_relaxed);
    }

    bool Lamp::selectEffect(const char* name)
    {
        const core::EffectInfo* info = core::Registry::find(name);
        if (info == nullptr) return false;
        selectEffect(info);
        return true;
    }

    void Lamp::selectCategory(core::Category c)
    {
        const core::EffectInfo* info = lastInCategory_[uint8_t(c)].load(std::memory_order_relaxed);
        selectEffect(info != nullptr ? info : core::Registry::first(c));
    }

    bool Lamp::selectCategory(const char* name)
    {
        core::Category c{};
        if (!core::Registry::categoryByName(name, c) || core::Registry::count(c) == 0) return false;
        selectCategory(c);
        return true;
    }

    void Lamp::nextEffect()
    {
        const core::EffectInfo* e = selectedEffect();
        const core::Favourites marked = favourites();
        if (marked.present() != 0)
        {
            selectEffect(marked.next(e)); // none: the only favourite is on already
            return;
        }
        selectEffect(core::Registry::next(e));
    }

    core::Favourites Lamp::favourites() const
    {
        core::Favourites f;
        for (uint8_t i = 0; i < core::Favourites::kMax; ++i)
            f.ids[i] = uint32_t(hal::storage().getInt(app::keys::kFavourites + i, 0));
        return f;
    }

    bool Lamp::setFavourite(bool on)
    {
        const core::EffectInfo* info = selectedEffect();
        const core::Favourites was = favourites();
        core::Favourites f = was;
        if (info == nullptr || !f.set(info->id(), on)) return false;
        for (uint8_t i = 0; i < core::Favourites::kMax; ++i)
        {
            if (f.ids[i] == was.ids[i]) continue;
            if (f.ids[i] != 0) hal::storage().setInt(app::keys::kFavourites + i, int32_t(f.ids[i]));
            else hal::storage().remove(app::keys::kFavourites + i); // 8 bytes of heap back
        }
        markChanged();
        return true;
    }

    void Lamp::setCarousel(int32_t minutes)
    {
        carouselMinutes_ = core::Carousel::allowed(minutes);
        hal::storage().setInt(app::keys::kCarousel, carouselMinutes_);
        ownerBusy_.store(true, std::memory_order_relaxed);
        markChanged();
    }

    bool Lamp::shuffle() const { return hal::storage().getInt(app::keys::kShuffle, 0) != 0; }

    void Lamp::setShuffle(bool on)
    {
        hal::storage().setInt(app::keys::kShuffle, on ? 1 : 0);
        markChanged();
    }

    BeaconOut Lamp::takeBeacon()
    {
        const BeaconOut out = beaconOut_;
        beaconOut_ = BeaconOut::None;
        return out;
    }

    void Lamp::tickBeacon(uint32_t nowMs)
    {
        beacon_.step(nowMs);
        if (beaconPressed_.load(std::memory_order_relaxed))
        {
            beaconPressed_.store(false, std::memory_order_relaxed);
            if (beacon_.answer(nowMs)) beaconOut_ = BeaconOut::Answer;
            else if (beacon_.maySend(nowMs)) beaconOut_ = BeaconOut::Greeting;
        }
        if (beacon_.calling() == calling_) return;
        calling_ = beacon_.calling();
        markChanged();
        activated_ = true; // the panel's button changes its meaning: rebuild
    }

    uint8_t Lamp::beaconPercent() const
    {
        return quietLimit(core::Beacon::percent(brightnessPercent_, core::env().clock));
    }

    uint8_t Lamp::quietLimit(uint8_t percent) const
    {
        const uint8_t limit = routine_.quiet() ? routine_.quietHours().percent : 100;
        return limit != 0 && limit < percent ? limit : percent;
    }

    void Lamp::turnCarousel(uint32_t nowMs)
    {
        const bool busy = ownerBusy_.load(std::memory_order_relaxed);
        if (busy) ownerBusy_.store(false, std::memory_order_relaxed);

        const core::EffectInfo* e = selectedEffect();
        const bool run = !busy && !plain_ && isOn() && !overriding_ && e != nullptr && !occupied() &&
            // A change goes through black: not for somebody falling asleep or waking up.
            !routine_.fading() && !routine_.dawn();
        if (!carousel_.due(nowMs, carouselMinutes_, run)) return;

        const core::Favourites marked = favourites();
        // Multiplied so that the jitter in the low bits reaches all of them.
        selectEffect(shuffle() ? marked.shuffled(e, (hal::micros() * 2654435761u) >> 8) : marked.next(e), false);
    }

    bool Lamp::occupied() const
    {
        // A countdown lives in the effect and would be lost with it; the matrix
        // check and the guide are being looked at.
        const core::EffectInfo* e = selectedEffect();
        return guide_ != nullptr || checking_.load(std::memory_order_relaxed) ||
            (isOn() && e != nullptr && e->id() == core::fnv1a("Таймер"));
    }

    bool Lamp::engaged() const
    {
        return occupied() || routine_.dawn() || routine_.sleepLeft() != 0 || beacon_.active();
    }

    void Lamp::prevEffect() { selectEffect(core::Registry::prev(selectedEffect())); }

    void Lamp::setPower(bool on)
    {
        routine_.touch(); // also when nothing changes: "on" to a lamp fading out
        checking_.store(false, std::memory_order_relaxed);
        if (isOn() == on) return;
        wantOn_.store(on, std::memory_order_relaxed);
        hal::storage().setInt(app::keys::kPower, on ? 1 : 0);
        hal::storage().saveSoon();
        markChanged();
    }

    void Lamp::setBrightness(uint8_t percent)
    {
        routine_.touch();
        // Never 0: a lamp that is on and dark looks broken. Off is the switch.
        percent = percent > 100 ? 100 : percent < 1 ? 1 : percent;
        if (percent == brightnessPercent_) return;
        brightnessPercent_ = percent;
        brightnessScaled_.store(core::gammaCorrect(brightnessPercent_), std::memory_order_relaxed);
        hal::storage().setInt(app::keys::kBrightness, brightnessPercent_);
        markChanged();
    }

    bool Lamp::consumeChanged()
    {
        const bool was = changed_;
        changed_ = false;
        return was;
    }

    bool Lamp::consumeActivated()
    {
        // Load then store, not exchange (none on xtensa-lx106). An activation
        // landing between the two is at least 300 ms after the previous one.
        const bool was = activated_.load(std::memory_order_acquire);
        if (was) activated_.store(false, std::memory_order_relaxed);
        return was;
    }

    void Lamp::handle(hal::Gesture g, uint32_t nowMs)
    {
        if (g != hal::Gesture::None) handledMs_ = nowMs | 1;
        if (g == hal::Gesture::Help)
        {
            help_ = true;
            return;
        }
        // The first touch only clears the pictures away: they are in front of
        // the lamp, and nothing behind them should change unseen.
        if (guide_ != nullptr)
        {
            if (g == hal::Gesture::Click) endGuide();
            return;
        }
        const bool holding = g == hal::Gesture::HoldTick || g == hal::Gesture::HoldEnd;
        if (holding && holdAnswered_) return;
        // Whatever the touch would have done, on a lamp that is being called
        // it says "seen". A hold that was already going on does not.
        if (g != hal::Gesture::None && !holding)
        {
            holdAnswered_ = beacon_.calling() && g == hal::Gesture::HoldStart;
            if (beacon_.answer(nowMs))
            {
                beaconOut_ = BeaconOut::Answer;
                // Awake as well: one touch is enough for both. A lamp going
                // out on the sleep timer goes on doing so.
                if (routine_.dawn()) routine_.touch();
                return;
            }
        }
        // Woken up: the first thing the hand does only stops the dawn.
        if (g != hal::Gesture::None && routine_.dawn())
        {
            routine_.touch();
            holdIgnored_ = g == hal::Gesture::HoldStart || g == hal::Gesture::HoldTick;
            return;
        }
        if (holdIgnored_ && g != hal::Gesture::None)
        {
            holdIgnored_ = g == hal::Gesture::HoldTick;
            if (holdIgnored_ || g == hal::Gesture::HoldEnd) return;
        }

        switch (g)
        {
        // The most frequent action gets the simplest gesture; the previous
        // effect is a panel/MQTT affair.
        case hal::Gesture::Click:
            // Faded out on the sleep timer: it looks off, so a tap means on.
            if (isOn() && routine_.looksOff()) routine_.touch();
            else togglePower();
            break;
        case hal::Gesture::DoubleClick:
            // On a dark lamp the change would go unseen; it lights up instead.
            if (isOn()) nextEffect();
            else setPower(true);
            break;
        case hal::Gesture::TripleClick: pressBeacon();
            break;
        case hal::Gesture::HoldStart:
            // Each hold sweeps the opposite way from the previous one, so
            // dimming never means going all the way up first.
            holdDirection_ = int8_t(-holdDirection_);
            lastHoldStepMs_ = nowMs;
            if (!isOn())
            {
                // A night light, growing for as long as the finger stays.
                holdDirection_ = 1;
                setBrightness(kNightPercent);
                setPower(true);
            }
            break;
        case hal::Gesture::HoldTick:
            {
                // poll() reports HoldTick on every loop; the sweep is paced here.
                if (nowMs - lastHoldStepMs_ < kHoldStepMs) break;
                lastHoldStepMs_ = nowMs;
                int next = brightnessPercent_ + holdDirection_;
                if (next > 100) next = 100;
                if (next < 1) next = 1;
                setBrightness(uint8_t(next));
                break;
            }
        case hal::Gesture::HoldEnd: hal::storage().saveSoon();
            break;
        default: break;
        }
    }

    Lamp& lamp()
    {
        static Lamp instance;
        return instance;
    }
}
