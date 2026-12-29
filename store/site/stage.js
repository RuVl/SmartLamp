// The lamps on the page. preview.js runs an effect and plays it, lamp3d.js draws
// the lamp; this puts the two together and adds what a shop needs: lamps that
// light up when they come into view and give their effect back when long gone, one
// lamp in the foreground while the rest wait, a slow change from one effect to
// another, and the light a lamp throws on what is around it.

import {play} from './preview.js';
import {mountLamp} from './lamp3d.js';

const ZOOM = 2.25;    // the lamp fills a 13:22 canvas, with air for its outline
const SPARE = 12;     // effects kept out of sight, for scrolling back
const FADE_MS = 1400; // slow, as docs/effect-design.md wants every change
const GLOW_MS = 90;   // how often the light around is brought up to date
const LONGEST_STEP_MS = 100;

const calm = matchMedia('(prefers-reduced-motion: reduce)');

export class Stage {
    /** moments: effect id -> [seed, ms], where the effect begins; by chance for the rest. */
    constructor(moments = new Map()) {
        this.moments = moments;
        this.lib = null;
        this.lamps = new Set();
        this.paused = false;
        this.focus = null; // while set, only this lamp runs
        this.seen = new IntersectionObserver((entries) => {
            for (const e of entries) {
                e.target.lamp.near = e.isIntersecting;
                if (e.isIntersecting) e.target.lamp.start();
            }
            const idle = [...this.lamps].filter((l) => l.show && !l.near && !l.close);
            for (const l of idle.slice(0, Math.max(0, idle.length - SPARE))) l.putOut();
        }, {rootMargin: '120px'});
    }

    /** Lamps stand still: the person asked for it, here or in the system. */
    get frozen() { return this.paused || calm.matches; }

    setLib(lib) {
        this.lib = lib;
        for (const l of this.lamps) if (l.near) l.start();
    }

    /** canvas: where to draw; around: the element that gets --glow and --lux. */
    add(canvas, around, {close = false} = {}) {
        const lamp = new Lamp(this, canvas, around, close);
        this.lamps.add(lamp);
        canvas.lamp = lamp;
        this.seen.observe(canvas);
        return lamp;
    }
}

class Lamp {
    constructor(stage, canvas, around, close) {
        Object.assign(this, {stage, canvas, around, close, near: false, effect: null, show: null, player: null,
            view: null, old: null, fade: 0, mixed: null, light: null, lightAt: 0, drawnAt: 0, lit: false});
    }

    /** Puts an effect on the lamp; the one before it slowly gives way. */
    play(id) {
        this.effect = id;
        this.player?.stop();
        this.old?.free();
        this.old = this.show;
        this.show = this.player = null;
        if (this.near) this.start();
    }

    start() {
        const {lib} = this.stage;
        if (!lib || this.show || this.effect === null) return;
        const [seed, skip] = this.stage.moments.get(this.effect) ?? [];
        try {
            this.show = lib.create(this.effect, {seed});
        } catch (e) {
            console.warn('preview', this.effect, e);
            return;
        }
        this.view ??= mountLamp(this.canvas, {scene: 'none', zoom: ZOOM, maxPixelRatio: this.close ? 2 : 1.5});
        this.fade = this.old && !this.stage.frozen ? FADE_MS : 0;
        this.lit = false;
        // play() sees this object as the lamp: it asks whether to draw, and draws.
        this.player = play(this.show, this, {fps: this.close ? 60 : 24, skip});
    }

    putOut() {
        this.player?.stop();
        this.show?.free();
        this.old?.free();
        this.show = this.old = this.player = null;
    }

    remove() {
        this.putOut();
        this.stage.seen.unobserve(this.canvas);
        this.stage.lamps.delete(this);
        this.view?.dispose();
    }

    get visible() {
        const {focus, paused} = this.stage;
        return this.view.visible && (!focus || focus === this) && !(paused && this.lit);
    }

    draw(pixels) {
        const now = performance.now(), dt = Math.min(now - this.drawnAt, LONGEST_STEP_MS);
        this.drawnAt = now;
        this.view.draw(this.fade > 0 ? this.blend(pixels, dt) : pixels);
        if (this.fade <= 0) {
            this.old?.free();
            this.old = null;
        }
        this.lit = true;
        this.canvas.classList.add('lit');
        if (now - this.lightAt > GLOW_MS || this.stage.frozen) this.shine(now);
    }

    blend(pixels, dt) {
        this.fade -= dt;
        this.old.step(dt);
        const t = 1 - Math.max(0, this.fade) / FADE_MS, k = t * t * (3 - 2 * t), was = this.old.pixels;
        this.mixed ??= new Uint8Array(pixels.length);
        for (let i = 0; i < pixels.length; ++i) this.mixed[i] = was[i] + (pixels[i] - was[i]) * k;
        return this.mixed;
    }

    // The colour at full strength in one property and its amount in the other, so
    // that the style sheet can lay it on a wall and on a table differently.
    shine(now) {
        const rgb = this.view.glow, top = Math.max(...rgb, 1);
        const to = [...rgb.map((v) => v / top * 255), Math.min(1, top / 255 * 1.25)];
        this.light = this.light && now - this.lightAt < 500 ? this.light.map((v, i) => v + (to[i] - v) * 0.25) : to;
        this.lightAt = now;
        this.around.style.setProperty('--glow', this.light.slice(0, 3).map(Math.round).join(' '));
        this.around.style.setProperty('--lux', this.light[3].toFixed(3));
    }

    set(key, value) {
        this.show?.set(key, value);
        this.touched();
    }

    press(key) {
        this.show?.press(key);
        this.touched();
    }

    // A lamp that stands still has to show what the knob did all the same.
    touched() {
        if (!this.show || !this.stage.frozen) return;
        this.show.skip(1000);
        this.draw(this.show.pixels);
    }

    rotate(angle) {
        this.view?.rotate(angle);
    }
}
