// Keeps the lamps on the page alive: one clock for all of them.
//
// Every lamp in sight runs its own copy of the effect. A phone cannot draw a
// dozen of them sixty times a second and has no need to: the lamps on the
// shelves share a few milliseconds of every frame, the one looked at closely
// gets every frame. What is out of sight, behind the open sheet or in a hidden
// tab stands still and costs nothing.

import {mountLamp} from './lamp3d.js';

const SHELF_MS = 1000 / 24;   // a frame of a lamp on the shelf
const BUDGET_MS = 7;          // what all the shelf lamps may take of one screen frame
const STEP_MS = 34;           // effects are made for 60 fps: longer steps look like jerks
const WARMUP_MS = 4000;       // snow has to fall and flames to rise before the first look
const FADE_MS = 1400;         // one effect gives way to another as docs/effect-design.md wants
const GLOW_MS = 90;
const ZOOM = 2.25;            // the lamp fills its canvas, with air for the rim's glow
const SPARE = 6;              // effects kept running out of sight, for scrolling back

const still = matchMedia('(prefers-reduced-motion: reduce)');

function advance(show, ms) {
    if (ms > 100 && show.skip) return show.skip(ms);
    while (ms > 0) {
        show.step(Math.min(ms, STEP_MS));
        ms -= STEP_MS;
    }
}

// A frame's mean colour as the eye takes it: mostly dark, it still lights a room.
function meanOf(px) {
    const sum = [0, 0, 0];
    for (let i = 0; i < px.length; ++i) sum[i % 3] += px[i];
    return sum.map((v) => Math.sqrt(v / (px.length / 3) / 255) * 255);
}

// That colour at full strength, and how much of it there is.
function lightOf(rgb) {
    const top = Math.max(...rgb, 1);
    return [...rgb.map((v) => v / top * 255), Math.min(1, top / 255 * 1.25)];
}

export class Stage {
    constructor() {
        this.lib = null;
        this.lamps = new Set();
        this.paused = false;
        this.focus = null; // while set, only this lamp runs
        this.seen = new IntersectionObserver((entries) => {
            for (const e of entries) {
                e.target.lamp.visible = e.isIntersecting;
                if (e.isIntersecting) this.wake();
            }
            this.release();
        }, {rootMargin: '80px'});
        this.last = 0;
        this.queued = false;
        this.tick = this.tick.bind(this);
        document.addEventListener('visibilitychange', () => this.wake());
        still.addEventListener('change', () => this.wake());
    }

    get frozen() { return this.paused || still.matches; }

    setLib(lib) {
        this.lib = lib;
        this.wake();
    }

    setPaused(on) {
        this.paused = on;
        this.wake();
    }

    setFocus(lamp) {
        this.focus = lamp;
        this.wake();
    }

    // canvas: where to draw; glow: the element that gets --glow and --lux.
    add(canvas, glow, {close = false} = {}) {
        const lamp = new Lamp(this, canvas, glow, close);
        this.lamps.add(lamp);
        canvas.lamp = lamp;
        this.seen.observe(canvas);
        return lamp;
    }

    // Effects that nobody has seen for a while give their memory back; the
    // preview has room for a limited number of them.
    release() {
        const idle = [...this.lamps].filter((l) => l.show && !l.visible && !l.close);
        for (const l of idle.slice(0, Math.max(0, idle.length - SPARE))) l.putOut();
    }

    wake() {
        if (this.queued) return;
        this.queued = true;
        requestAnimationFrame(this.tick);
    }

    tick(now) {
        this.queued = false;
        if (document.hidden || !this.lib) {
            this.last = 0;
            return;
        }
        // After a pause the lamps go on from where they were, not from where
        // they would have been.
        const dt = this.last ? Math.min(now - this.last, 100) : 16;
        this.last = now;
        const start = performance.now();
        const due = [...this.lamps].filter((l) => l.visible && (!this.focus || l === this.focus));
        // Starting an effect costs as much as many frames of it: one at a time.
        const late = due.find((l) => !l.show && l.wanted !== null && !l.failed);
        late?.start();
        const running = due.filter((l) => l.show);
        let more = !!late;
        // The one that has waited longest goes first, so a slow phone slows all
        // the lamps a little instead of stopping the last ones.
        running.sort((a, b) => b.close - a.close || b.owed - a.owed);
        for (const l of running) {
            if (this.frozen && !l.alive) {
                if (l.stale) l.paint(0);
                continue;
            }
            more = true;
            l.owed += dt;
            if (!l.close && (l.owed < SHELF_MS || performance.now() - start > BUDGET_MS)) continue;
            const ms = Math.min(l.owed, 100);
            l.owed = 0;
            l.paint(ms, now);
        }
        if (more) this.wake();
        else this.last = 0;
    }
}

class Lamp {
    constructor(stage, canvas, glow, close) {
        Object.assign(this, {stage, canvas, glow, close, visible: false, owed: 0, stale: true, alive: false,
            show: null, failed: false, wanted: null, values: null, old: null, fade: 0, glowAt: 0, light: null, mixed: null, view: null});
    }

    // Puts an effect on the lamp. The one before it fades away on a lamp seen
    // from close up; on the shelf a lamp keeps its effect for good.
    play(id, values = null) {
        this.wanted = id;
        this.values = values;
        this.failed = false;
        this.old?.free();
        this.old = null;
        if (this.close && this.show && !this.stage.frozen) {
            this.old = this.show;
            this.fade = FADE_MS;
        } else this.show?.free();
        this.show = null;
        this.stage.wake();
    }

    start() {
        try {
            this.show = this.stage.lib.create(this.wanted);
        } catch (e) {
            console.warn('preview', this.wanted, e);
            this.failed = true;
        }
        this.canvas.toggleAttribute('data-dark', this.failed);
        if (this.failed) return;
        for (const [key, value] of Object.entries(this.values ?? {})) this.show.set(key, value);
        advance(this.show, WARMUP_MS);
        this.stale = true;
    }

    putOut() {
        this.show?.free();
        this.show = null;
    }

    set(key, value) {
        (this.values ??= {})[key] = value;
        this.show?.set(key, value);
        this.touched();
    }

    press(key) {
        this.show?.press(key);
        this.touched();
    }

    // With motion switched off a moved slider still has to show what it did.
    touched() {
        if (this.stage.frozen && !this.alive && this.show) advance(this.show, 700);
        this.stale = true;
        this.stage.wake();
    }

    rotate(angle) {
        this.view?.rotate(angle);
        this.stale = true;
        this.stage.wake();
    }

    resize() {
        this.view?.resize();
        this.stale = true;
        this.stage.wake();
    }

    paint(ms, now = performance.now()) {
        this.view ??= mountLamp(this.canvas, {scene: 'none', zoom: ZOOM, maxPixelRatio: this.close ? 2 : 1.5});
        this.stale = false;
        advance(this.show, ms);
        let px = this.show.pixels;
        if (this.old) {
            this.fade -= ms;
            if (this.fade <= 0) {
                this.old.free();
                this.old = null;
            } else {
                advance(this.old, ms);
                const t = 1 - this.fade / FADE_MS, k = t * t * (3 - 2 * t), was = this.old.pixels;
                this.mixed ??= new Uint8Array(px.length);
                for (let i = 0; i < px.length; ++i) this.mixed[i] = was[i] + (px[i] - was[i]) * k;
                px = this.mixed;
            }
        }
        this.view.draw(px);
        this.canvas.classList.add('lit');
        if (this.light && now - this.glowAt < GLOW_MS) return;
        this.glowAt = now;
        const to = lightOf(this.view.glow ?? meanOf(px));
        this.light = this.light && ms ? this.light.map((v, i) => v + (to[i] - v) * 0.25) : to;
        const [r, g, b, lux] = this.light;
        this.glow.style.setProperty('--glow', `${r | 0} ${g | 0} ${b | 0}`);
        this.glow.style.setProperty('--lux', lux.toFixed(3));
    }

    remove() {
        this.stage.seen.unobserve(this.canvas);
        this.stage.lamps.delete(this);
        this.show?.free();
        this.old?.free();
        this.view?.dispose();
        this.show = this.old = this.view = null;
    }
}
