// Live previews: every effect of the lamp, computed in the browser from the
// lamp's own sources (src/wasm, built by tools/wasm.py into preview.wasm).
//
//     const lib = await loadPreview();                  // once per page
//     const view = lib.create(lib.effects()[0].id);     // one per card
//     const lamp = mountLamp(canvas);                   // lamp3d.js
//     const player = play(view, lamp);                  // or step() and draw() by hand
//     ...
//     player.stop(); view.free(); lamp.dispose();
//
// All previews live in one WebAssembly instance and do not affect each other.

const RAW = -1;

/**
 * Loads the module; call once and share the result.
 * @param {string|URL} [url] where preview.wasm is
 */
export async function loadPreview(url = new URL('preview.wasm', import.meta.url)) {
    const response = await fetch(url);
    if (!response.ok) throw new Error(`preview.wasm: HTTP ${response.status}`);
    // Not instantiateStreaming: it insists on the application/wasm type, which
    // a plain file server may not send, and the file is small.
    const {instance} = await WebAssembly.instantiate(await response.arrayBuffer(), {});
    const wasm = instance.exports;
    wasm._initialize();

    // The module has no allocator, so its memory never grows and views into it
    // stay good.
    const memory = new Uint8Array(wasm.memory.buffer);
    const buffer = memory.subarray(wasm.buffer(), wasm.buffer() + wasm.buffer_size());
    const encoder = new TextEncoder();
    const decoder = new TextDecoder();

    // NUL-terminated strings, one after another; cut to what fits.
    const put = (...strings) => {
        let at = 0;
        for (const s of strings) {
            at += encoder.encodeInto(s, buffer.subarray(at, buffer.length - strings.length)).written;
            buffer[at++] = 0;
        }
    };

    const catalogue = Array.from({length: wasm.effect_count()}, (_, i) => {
        wasm.describe(i);
        return JSON.parse(decoder.decode(buffer.subarray(0, buffer.indexOf(0))));
    });

    /**
     * Every effect in the lamp's order: {id, name, category, params}. A param
     * is {key, label, kind, min, max, def, options?, spring?}: `def` in the
     * form set() takes, `options` one string separated by ";".
     */
    const effects = () => catalogue;

    /**
     * A running effect.
     * @param {number} id
     * @param {object} [opts]
     * @param {number} [opts.seed] the same seed plays the same way; random by default
     * @param {number|null} [opts.brightness] percent, 50 as on a new lamp; null
     *     gives the effect's own colours, without gamma and the current limit
     * @param {string} [opts.text] what text effects show
     * @param {number|null} [opts.time] the lamp's local time at the start, in ms
     *     as if it were UTC, then run by step(); the browser's clock by default,
     *     null for a lamp that does not know the time
     */
    const create = (id, {seed, brightness = 50, text = 'Привет!', time} = {}) => {
        let clockMs = 0; // the preview's own time: the sum of the steps
        let shownMs = 0; // the same as whole ms, which is what an effect gets
        const now = () => {
            if (time === null) return NaN;
            if (time !== undefined) return time + shownMs;
            const date = new Date();
            return date.getTime() - date.getTimezoneOffset() * 60000;
        };

        put(text);
        const slot = wasm.create(id, seed ?? Math.floor(Math.random() * 2 ** 32), brightness ?? RAW, now());
        if (slot === -1) throw new Error(`нет эффекта ${id}`);
        if (slot < 0) throw new Error('слишком много превью сразу: освободите ненужные через free()');
        const at = wasm.pixels(slot);
        const pixels = memory.subarray(at, at + 16 * 16 * 3);
        let begun = false;
        let freed = false;

        const advance = (dtMs) => {
            if (freed) return false;
            if (!begun) {
                // Late, so that params set right after create() are what the
                // effect starts with.
                begun = true;
                wasm.begin(slot, now());
            }
            // Whole milliseconds without drift: 60 a second comes out as the
            // lamp's own 17, 16, 17.
            clockMs += Math.max(0, dtMs);
            const dt = Math.round(clockMs) - shownMs;
            shownMs += dt;
            wasm.render(slot, dt, now());
            return true;
        };

        return {
            id,

            /** 16x16 RGB, row 0 at the bottom, x to the right seen from outside:
             *  the bytes the strip gets. The same array for good, filled by step(). */
            pixels,

            /**
             * Sets a parameter: a number, a boolean, "#rrggbb" for a colour,
             * "20..80" for a range, "30,-50" for a joystick, any string for a
             * text. False if there is no such param or the value makes no sense.
             */
            set(key, value) {
                if (freed) return false;
                put(String(key), typeof value === 'boolean' ? String(+value) : String(value));
                return wasm.set_param(slot) === 1;
            },

            /** Presses a button param. */
            press(key) {
                return this.set(key, 1);
            },

            /** Brightness in percent, null for the raw colours; shows from the next step(). */
            setBrightness(percent) {
                if (!freed) wasm.set_brightness(slot, percent ?? RAW);
            },

            /** Moves the effect on by dtMs and draws it into `pixels`. */
            step(dtMs) {
                if (advance(dtMs)) wasm.present(slot);
            },

            /** Runs `ms` of the effect at once, at 60 frames a second: many
             *  start from an empty lamp and need a few seconds to fill it. */
            skip(ms) {
                for (let left = ms; left > 0; left -= 1000 / 60) if (!advance(1000 / 60)) return;
                if (!freed) wasm.present(slot);
            },

            /** Gives the slot back. `pixels` then belongs to whoever comes next. */
            free() {
                if (freed) return;
                freed = true;
                wasm.destroy(slot);
            },
        };
    };

    return {effects, create};
}

// ------------------------------------------------------------------ playing --
// One loop for all cards of the page. It draws only what is on screen, and no
// more than fits its share of a frame: on a slow phone the cards take turns -
// each runs at the right speed, with fewer frames - and scrolling stays smooth.

const BUDGET_MS = 9;
const LONGEST_STEP_MS = 250; // a card's turn may be that long in coming; a pause is not caught up with
const players = new Set();
let queue = [];              // whose turn it is, longest waiting first
let running = 0;
let cardMs = 1;              // what a card costs here, lately

function loop(now) {
    running = 0;
    if (!players.size || document.hidden) return; // visibilitychange starts it again
    const began = performance.now();
    let drawn = 0;
    queue = queue.filter((p) => players.has(p));
    for (const p of queue) {
        if (drawn && ((drawn + 1) * cardMs > BUDGET_MS || performance.now() - began > BUDGET_MS)) break;
        if (p.tick(now)) drawn++;
    }
    queue.sort((a, b) => a.drawn - b.drawn);
    // The lamps draw in a microtask of their own, asked for above: only after
    // it is the cost known.
    if (drawn) queueMicrotask(() => {
        cardMs += ((performance.now() - began) / drawn - cardMs) * 0.1;
    });
    running = requestAnimationFrame(loop);
}

function wake() {
    if (!running && players.size && !document.hidden) running = requestAnimationFrame(loop);
}

const reducedMotion = globalThis.matchMedia?.('(prefers-reduced-motion: reduce)');
globalThis.document?.addEventListener('visibilitychange', wake);

/**
 * Plays a preview on a lamp until stop(). For someone who asked the system for
 * less motion it shows a still picture instead, unless `motion` is 'always' -
 * for a play button they pressed themselves.
 * @param view from lib.create()
 * @param lamp from mountLamp()
 * @param {object} [opts]
 * @param {number} [opts.fps] at most this many frames a second; 30 is enough for a card
 * @param {number} [opts.skip] ms of the effect to run before the first picture
 * @param {'auto'|'always'} [opts.motion]
 */
export function play(view, lamp, {fps = 30, skip = 4000, motion = 'auto'} = {}) {
    // A little under the interval: animation frames come a hair early and late,
    // and an exact comparison would drop every other one of them.
    const interval = 1000 / fps - 4;
    let started = false;
    let still = false;
    let last = 0;

    const player = {
        drawn: 0, // when it last had its turn, for the loop's order
        /** Its turn; true if there was something to draw. */
        tick(now) {
            if (!lamp.visible) {
                last = 0;
                return false;
            }
            if ((still && started) || (last && now - last < interval)) return false;
            player.drawn = now;
            if (!started) {
                started = true;
                view.skip(skip);
                lamp.draw(view.pixels);
                last = now;
                return true;
            }
            view.step(last ? Math.min(now - last, LONGEST_STEP_MS) : 1000 / 60);
            last = now;
            lamp.draw(view.pixels);
            return true;
        },
    };

    const settle = () => {
        still = motion !== 'always' && !!reducedMotion?.matches;
    };
    settle();
    reducedMotion?.addEventListener('change', settle);
    players.add(player);
    queue.unshift(player);
    wake();

    return {
        /** Call after set() or press(): a still picture then shows the change. */
        refresh() {
            if (!still || !started) return;
            view.skip(1000);
            lamp.draw(view.pixels);
        },
        /** True while the picture stands still because the person asked for that. */
        get still() {
            return still;
        },
        stop() {
            players.delete(player);
            reducedMotion?.removeEventListener('change', settle);
        },
    };
}
