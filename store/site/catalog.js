// What the storefront knows, without a page around it: reading catalog.json,
// reading the lamp's state, and working out what can be done with each effect.
// Nothing here touches the DOM, so the tests run it in plain node.

export const SCHEMA = 1;
export const SECTOR = 4096;
const SHARED = 0xff000; // flash that the firmware and the effects share, up to kTableAddress in src/modules/Store.cpp

// The store's first twelve: they lived in the firmware before the store did, and
// a lamp's owner puts them back, or a new one starts with them, by one button (the lamp's page holds the same list).
export const FORMER = ['Лавовая лампа', 'Костёр', 'Свеча', 'Угли', 'Дождь на стекле', 'Небо за окном',
    'Северное сияние', 'Кот на окне', 'Летняя ночь', 'Листопад', 'Ночной поезд', 'Плющ'];

const KINDS = ['slider', 'hue', 'switch', 'select', 'color', 'range', 'button', 'joystick', 'text'];

export class CatalogError extends Error {
    constructor(code, message) {
        super(message);
        this.code = code; // 'newer' | 'broken'
    }
}

// The effect's id as the lamp has it: FNV-1a of the name's UTF-8 bytes.
export function fnv1a(text) {
    let h = 0x811c9dc5;
    for (const b of new TextEncoder().encode(text)) h = Math.imul(h ^ b, 0x01000193) >>> 0;
    return h;
}

const LATIN = {а: 'a', б: 'b', в: 'v', г: 'g', д: 'd', е: 'e', ё: 'e', ж: 'zh', з: 'z', и: 'i', й: 'y', к: 'k', л: 'l',
    м: 'm', н: 'n', о: 'o', п: 'p', р: 'r', с: 's', т: 't', у: 'u', ф: 'f', х: 'h', ц: 'ts', ч: 'ch', ш: 'sh', щ: 'sch',
    ъ: '', ы: 'y', ь: '', э: 'e', ю: 'yu', я: 'ya'};

// «Северное сияние» -> "severnoe-siyanie": a link that survives being pasted
// into a chat, where Cyrillic turns into percent signs.
export const slugOf = (name) => [...name.toLowerCase()].map((c) => LATIN[c] ?? c).join('')
    .replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');

const fold = (s) => s.toLowerCase().replaceAll('ё', 'е').trim();
const text = (v, max) => typeof v === 'string' ? v.slice(0, max) : '';
const count = (v) => Number.isFinite(v) && v >= 0 ? Math.floor(v) : 0;
const isId = (v) => Number.isInteger(v) && v >= 0 && v <= 0xffffffff;

function readParam(p) {
    if (!p || typeof p.key !== 'string' || !KINDS.includes(p.kind)) return null;
    const options = Array.isArray(p.options) ? p.options.map(String)
        : typeof p.options === 'string' && p.options ? p.options.split(';') : [];
    if (p.kind === 'select' && !options.length) return null;
    const scale = p.kind === 'hue' ? [0, 255] : [p.min, p.max];
    if (['slider', 'range'].includes(p.kind) && !(scale[0] < scale[1])) return null;
    return {key: p.key, label: text(p.label, 80) || p.key, kind: p.kind, min: scale[0], max: scale[1], def: p.def,
        options, spring: p.spring !== false};
}

function readEffect(e) {
    if (!e || !isId(e.id) || typeof e.name !== 'string' || !e.name.trim()) return null;
    const builds = (Array.isArray(e.builds) ? e.builds : [])
        .filter((b) => b && Number.isInteger(b.target) && count(b.size) > 0)
        .map((b) => ({...b, flash: count(b.flash) || Math.ceil(b.size / SECTOR) * SECTOR}));
    const builtin = e.builtin === true;
    if (!builtin && !builds.length) return null; // nothing to install and nothing built in
    const name = text(e.name.trim(), 60);
    return {
        id: e.id, name, slug: slugOf(name), category: text(e.category, 40) || 'Другое',
        description: text(e.description, 600).trim(), author: text(e.author, 60).trim() || 'SmartLamp',
        version: count(e.version) || 1, builtin, builds,
        params: (Array.isArray(e.params) ? e.params : []).map(readParam).filter(Boolean),
    };
}

// One bad entry must not close the shop: it is left out and the rest shown.
export function readCatalog(json) {
    if (!json || typeof json !== 'object' || !Array.isArray(json.effects))
        throw new CatalogError('broken', 'catalog.json has no list of effects');
    if (Number.isInteger(json.schema) && json.schema > SCHEMA)
        throw new CatalogError('newer', `catalog schema ${json.schema}`);
    const seen = new Set();
    const effects = json.effects.map(readEffect).filter((e) => e && e.category !== 'Система'
        && !seen.has(e.id) && seen.add(e.id));
    if (json.effects.length && !effects.length) throw new CatalogError('broken', 'no readable effect');
    const slugs = new Map();
    for (const e of effects) {
        if (slugs.has(e.slug) || !e.slug) e.slug = String(e.id);
        slugs.set(e.slug, e);
    }
    return {effects, skipped: json.effects.length - effects.length, roomForAll: roomForAll(effects, json.firmware)};
}

// Kilobytes mean little before one has seen the lamp's bar; that everything fits
// at once means a lot. Only said when the catalogue itself proves it.
function roomForAll(effects, firmware) {
    const size = count(firmware?.size), sum = effects.reduce((n, e) => n + (e.builds[0]?.flash ?? 0), 0);
    return size > 0 && Math.ceil(size / SECTOR) * SECTOR + sum <= SHARED;
}

// The lamp's answer to GET /module, as its page passes it on. null when it is
// not one: a message anybody could have sent.
export function readLamp(s) {
    if (!s || typeof s !== 'object' || !Array.isArray(s.list)) return null;
    const total = count(s.firmware) + count(s.modules) + count(s.free);
    if (!total) return null;
    const list = s.list.filter((m) => m && isId(m.id)).map((m) => ({
        id: m.id, size: count(m.size), flash: count(m.flash) || Math.ceil(count(m.size) / SECTOR) * SECTOR,
        version: count(m.version), name: text(m.name, 60) || 'Без имени', state: text(m.state, 20) || 'ok',
    }));
    return {
        target: s.target, format: s.format, abi: s.abi, exports: s.exports, arena: s.arena,
        matrix: Array.isArray(s.matrix) ? s.matrix.map(Number) : null,
        fw: text(s.fw, 20), dev: s.dev === true, error: text(s.error, 200), note: text(s.note, 300),
        firmware: count(s.firmware), modules: count(s.modules), free: count(s.free), total,
        builtin: new Set((Array.isArray(s.builtin) ? s.builtin : []).filter(isId)),
        list,
    };
}

const same = (a, b) => !a || !b || (a.length === b.length && a.every((v, i) => Number(v) === Number(b[i])));

// Why a build does not run on the lamp, null if it does: 'lamp' - made for
// another one; 'firmware' - wants a newer firmware; 'waiting' - the lamp's
// firmware is ahead, the store has not built the effect for it yet.
export function mismatch(b, lamp) {
    if (b.target !== lamp.target || !same(b.matrix, lamp.matrix)) return 'lamp';
    if (b.format > lamp.format || b.abi > lamp.abi || b.exports > lamp.exports || b.arena > lamp.arena) return 'firmware';
    if (b.format < lamp.format || b.abi < lamp.abi) return 'waiting';
    return null;
}

export function pickBuild(effect, lamp) {
    if (!lamp) return {build: effect.builds[0] ?? null, why: null};
    const reasons = effect.builds.map((b) => mismatch(b, lamp));
    const i = reasons.indexOf(null);
    if (i >= 0) return {build: effect.builds[i], why: null};
    return {build: null, why: ['firmware', 'waiting', 'lamp'].find((r) => reasons.includes(r)) ?? 'lamp'};
}

// What the person sees on an effect and may do with it.
//   builtin    comes with the lamp
//   ok         installed; `update` when the store has a newer one
//              (true for `repair` too when there is something to replace it with)
//   off        switched off by the lamp after two crashes
//   repair     installed but does not run (damaged, or for another firmware)
//   free       can be installed
//   noroom     can be, but the lamp has no room for it
//   unfit      no build for this lamp; `why` as in mismatch()
//   show       no lamp around: only looking
export function standing(effect, lamp) {
    const {build, why} = pickBuild(effect, lamp);
    const flash = build?.flash ?? effect.builds[0]?.flash ?? 0;
    if (!lamp) return {code: effect.builtin ? 'builtin' : 'show', flash, build};
    if (lamp.builtin.has(effect.id)) return {code: 'builtin', flash: 0, build: null};
    const own = lamp.list.find((m) => m.id === effect.id);
    if (own?.state === 'builtin') return {code: 'builtin', flash: own.flash, build: null, own};
    if (own) {
        const code = own.state === 'ok' ? 'ok' : own.state === 'off' ? 'off' : 'repair';
        // «Обновить всё» on the lamp's page also replaces what does not run.
        const update = !!build && (effect.version > own.version || code === 'repair');
        return {code, flash: own.flash, build, why, own, update};
    }
    // Built into newer firmware than this lamp has: there is no module of it.
    if (!effect.builds.length) return {code: 'unfit', flash: 0, build: null, why: 'firmware'};
    if (!build) return {code: 'unfit', flash, build: null, why};
    return {code: build.flash > lamp.free ? 'noroom' : 'free', flash: build.flash, build};
}

export function matches(effect, query) {
    const q = fold(query);
    return !q || [effect.name, effect.category, effect.description].some((s) => fold(s).includes(q));
}

// «4 КБ», «1,5 КБ»: whole when it is whole, as sectors are.
export function kb(bytes) {
    const v = bytes / 1024;
    return `${(v >= 100 ? Math.round(v) : Math.round(v * 10) / 10).toLocaleString('ru-RU')}\u00a0КБ`;
}

// 1 эффект, 2 эффекта, 5 эффектов
export function plural(n, one, few, many) {
    const d = n % 10, h = n % 100;
    return `${n} ${d === 1 && h !== 11 ? one : d >= 2 && d <= 4 && (h < 12 || h > 14) ? few : many}`;
}

// --- parameter values ------------------------------------------------------
// The catalogue may hold a composite default as the lamp's packed word or in
// the readable form; the preview is always given the readable one, which
// core::Param::parse() takes for every kind.

const int8 = (b) => b > 127 ? b - 256 : b;

export function unpack(param, v = param.def) {
    if (param.kind === 'color') {
        if (typeof v === 'string' && /^#[0-9a-f]{6}$/i.test(v)) return v.toLowerCase();
        const c = Number(v) & 0xffff, r = c >> 11, g = (c >> 5) & 63, b = c & 31;
        return '#' + [(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)]
            .map((x) => x.toString(16).padStart(2, '0')).join('');
    }
    if (param.kind === 'range') {
        const m = typeof v === 'string' && v.match(/^(\d+)\.\.(\d+)$/);
        const [lo, hi] = m ? [+m[1], +m[2]] : [Number(v) & 255, (Number(v) >> 8) & 255];
        const fit = (x) => Math.min(param.max, Math.max(param.min, x || 0));
        return [Math.min(fit(lo), fit(hi)), Math.max(fit(lo), fit(hi))];
    }
    if (param.kind === 'joystick') {
        const m = typeof v === 'string' && v.match(/^(-?\d+),(-?\d+)$/);
        return m ? [+m[1], +m[2]] : [int8((Number(v) >> 8) & 255), int8(Number(v) & 255)];
    }
    if (param.kind === 'text') return typeof v === 'string' ? v : '';
    if (param.kind === 'button') return 0;
    return Number(v) || 0;
}

export function pack(param, v) {
    if (param.kind === 'range') return `${v[0]}..${v[1]}`;
    if (param.kind === 'joystick') return `${v[0]},${v[1]}`;
    return v;
}
