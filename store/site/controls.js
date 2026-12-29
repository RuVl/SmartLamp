// The knobs of an effect, one widget per kind of core::Param, acting on the lamp
// in the picture. `onSet(param, value)` gets what the preview takes,
// `onPress(param)` a button's press.

import {h} from './dom.js';
import {pack, unpack} from './catalog.js';

let serial = 0;

// A text is cut the way the lamp cuts it: 64 bytes, never half a letter.
const TEXT_BYTES = 64;
function fitText(s) {
    const enc = new TextEncoder();
    while (enc.encode(s).length > TEXT_BYTES) s = [...s].slice(0, -1).join('');
    return s;
}

const track = (input) => input.style.setProperty('--at',
    `${(input.value - input.min) / (input.max - input.min) * 100}%`);

function slider(param, id, value, onInput, label) {
    const input = h('input', {type: 'range', id, min: param.min, max: param.max, value, 'aria-label': label,
        class: param.kind === 'hue' ? 'hue' : null});
    track(input);
    input.addEventListener('input', () => {
        track(input);
        onInput(+input.value);
    });
    return input;
}

const row = (param, id, out, ...widget) => h('div', {class: `knob knob-${param.kind}`},
    h('div', {class: 'knob-head'}, h('label', {for: id}, param.label), out), ...widget);

const makers = {
    slider(param, id, value, send) {
        const out = h('output', {for: id}, String(value));
        return row(param, id, out, slider(param, id, value, (v) => {
            out.textContent = v;
            send(v);
        }));
    },

    switch(param, id, value, send) {
        const box = h('input', {type: 'checkbox', role: 'switch', id});
        box.checked = value !== 0;
        box.addEventListener('change', () => send(box.checked ? 1 : 0));
        return h('div', {class: 'knob knob-switch'}, h('label', {for: id}, param.label, box));
    },

    select(param, id, value, send) {
        // A few choices are quicker seen than opened; a long list is not.
        if (param.options.length <= 4 && param.options.join('').length <= 44) {
            const group = h('div', {class: 'choices', role: 'radiogroup', 'aria-labelledby': `${id}-l`});
            param.options.forEach((name, i) => {
                const radio = h('input', {type: 'radio', name: id, value: i});
                radio.checked = i === value;
                radio.addEventListener('change', () => send(i));
                group.append(h('label', {}, radio, h('span', {}, name)));
            });
            return h('div', {class: 'knob knob-select'},
                h('div', {class: 'knob-head'}, h('span', {id: `${id}-l`}, param.label)), group);
        }
        const list = h('select', {id}, param.options.map((name, i) => h('option', {value: i}, name)));
        list.value = String(value);
        list.addEventListener('change', () => send(+list.value));
        return row(param, id, null, list);
    },

    color(param, id, value, send) {
        const input = h('input', {type: 'color', id, value});
        input.addEventListener('input', () => send(input.value));
        return h('div', {class: 'knob knob-color'}, h('label', {for: id}, param.label, input));
    },

    range(param, id, [lo, hi], send) {
        const out = h('output', {}, `${lo} – ${hi}`);
        const wrap = h('div', {class: 'span'});
        const show = () => {
            const at = (v) => `${(v - param.min) / (param.max - param.min) * 100}%`;
            wrap.style.setProperty('--lo', at(lo));
            wrap.style.setProperty('--hi', at(hi));
            out.textContent = `${lo} – ${hi}`;
        };
        const a = slider(param, id, lo, (v) => {
            lo = Math.min(v, hi);
            a.value = lo;
            show();
            send([lo, hi]);
        }, `${param.label}: от`);
        const b = slider(param, `${id}-hi`, hi, (v) => {
            hi = Math.max(v, lo);
            b.value = hi;
            show();
            send([lo, hi]);
        }, `${param.label}: до`);
        wrap.append(a, b);
        show();
        return row(param, id, out, wrap);
    },

    joystick(param, id, [x, y], send) {
        const dot = h('i');
        const pad = h('div', {class: 'pad', id, role: 'slider', tabindex: 0, 'aria-label': param.label,
            'aria-valuemin': -100, 'aria-valuemax': 100}, dot);
        const place = (nx, ny, tell = true) => {
            x = Math.max(-100, Math.min(100, Math.round(nx)));
            y = Math.max(-100, Math.min(100, Math.round(ny)));
            dot.style.left = `${50 + x * 0.38}%`;
            dot.style.top = `${50 - y * 0.38}%`;
            pad.setAttribute('aria-valuenow', x);
            pad.setAttribute('aria-valuetext', `вправо ${x}, вверх ${y}`);
            if (tell) send([x, y]);
        };
        const follow = (e) => {
            const r = pad.getBoundingClientRect();
            place(((e.clientX - r.left) / r.width * 2 - 1) * 130, (1 - (e.clientY - r.top) / r.height * 2) * 130);
        };
        const release = () => param.spring && place(0, 0);
        pad.addEventListener('pointerdown', (e) => {
            pad.setPointerCapture(e.pointerId);
            follow(e);
        });
        pad.addEventListener('pointermove', (e) => pad.hasPointerCapture(e.pointerId) && follow(e));
        pad.addEventListener('pointerup', release);
        pad.addEventListener('pointercancel', release);
        pad.addEventListener('keydown', (e) => {
            const move = {ArrowLeft: [-20, 0], ArrowRight: [20, 0], ArrowUp: [0, 20], ArrowDown: [0, -20]}[e.key];
            if (!move) return;
            e.preventDefault();
            place(x + move[0], y + move[1]);
        });
        pad.addEventListener('keyup', (e) => e.key.startsWith('Arrow') && release());
        pad.addEventListener('blur', release);
        place(x, y, false);
        return h('div', {class: 'knob knob-joystick'},
            h('div', {class: 'knob-head'}, h('span', {}, param.label)), pad);
    },

    text(param, id, value, send) {
        const input = h('input', {type: 'text', id, value: value || 'Привет!', autocomplete: 'off', maxlength: TEXT_BYTES});
        input.addEventListener('input', () => {
            const fit = fitText(input.value);
            if (fit !== input.value) input.value = fit;
            send(fit);
        });
        return row(param, id, null, input);
    },
};
makers.hue = makers.slider;

export function controls(params, {onSet, onPress}) {
    const presses = params.filter((p) => p.kind === 'button');
    const rows = params.filter((p) => p.kind !== 'button').map((p) =>
        makers[p.kind](p, `k${++serial}`, unpack(p), (v) => onSet(p, pack(p, v))));
    if (presses.length) {
        rows.push(h('div', {class: 'knob knob-press'},
            presses.map((p) => h('button', {type: 'button', class: 'btn soft', onclick: () => onPress(p)}, p.label))));
    }
    return rows;
}
