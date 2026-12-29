// The storefront's page: what is on the shelves, what is open, what the lamp says.

import {$, h, icon} from './dom.js';
import {FORMER, fnv1a, kb, matches, plural, readCatalog, standing} from './catalog.js';
import {connect} from './bridge.js';
import {controls} from './controls.js';
import {Stage} from './stage.js';

const SHOW_FIRST = ['Костёр', 'Кот на окне', 'Северное сияние', 'Лотос', 'Дождь на стекле', 'Парусник', 'Лавовая лампа',
    'Чашка чая', 'Ночной поезд', 'Угли'];
// What a lamp shows the moment it lights up: [seed, ms already played]. By chance
// some effects would open on their dullest second - an autumn with no leaf in the
// air, a sky before the aurora. The rest are good from the start.
const MOMENTS = {
    'Дождь на стекле': [2, 9000], 'Костёр': [3, 9000], 'Лавовая лампа': [2, 9000], 'Летняя ночь': [1, 10000],
    'Листопад': [1, 18000], 'Лотос': [1, 20000], 'Мельница': [1, 10000], 'Ночной поезд': [7, 12000],
    'Плющ': [2, 18000], 'Северное сияние': [8, 9000], 'Угли': [7, 12000],
};
const CATEGORIES = ['Свет', 'Пламя', 'Вода', 'Небо', 'Сцены', 'Переливы', 'Симуляции', 'Текст и время'];
const HERO_MS = 45000;      // the big lamp changes its effect by itself
const LOST_MS = 120000;     // nothing from the lamp for so long means it is gone
const ASK_MS = 300000;      // a question in the lamp's window nobody answers
const DONE_MS = 7000;
const LIST_SHORT = 6;

const stage = new Stage(new Map(Object.entries(MOMENTS).map(([name, moment]) => [fnv1a(name), moment])));
const cards = new Map();    // effect id -> {effect, el, lamp, ...}
let effects = [];
let lamp = null;            // the lamp's state, null while there is none
let bridge = null;          // null on a plain link
let silent = false;         // opened from a lamp that does not answer
let filter = 'all', query = '';
let listOpen = false;
const picked = new Set();
let busy = null;            // {what, ids, stage: 'ask' | 'work' | 'restart', id, share, written}
let notice = null;          // {good, title, text}
let noticeTimer = 0, lostTimer = 0;
const dock = $('#dock');    // held here: it moves in and out of the sheet, which is emptied
let sheet = null;           // {effect, lamp, action}
let previewFailed = false;

const say = (text) => { $('#live').textContent = text; };
const quoted = (e) => `«${e.name}»`;
const at = (e) => standing(e, bridge ? lamp : null);
const byId = (id) => effects.find((e) => e.id === id);
const nameOf = (id) => byId(id)?.name ?? lamp?.list.find((m) => m.id === id)?.name ?? 'эффект';

// ------------------------------------------------------------------- hero --

const hero = {lamp: null, effect: null, timer: 0, order: []};

function heroShow(effect) {
    hero.effect = effect;
    hero.lamp.play(effect.id);
    $('#hero-canvas').setAttribute('aria-label', `Лампа с эффектом ${quoted(effect)}`);
    // The answer to the headline. Not «сейчас горит»: a cat does not burn, and the
    // person's own lamp may be showing something else.
    $('#hero-now').replaceChildren(h('strong', {}, `${effect.name}.`),
        h('span', {class: 'about'}, effect.description && ` ${effect.description}`));
    clearTimeout(hero.timer);
    hero.timer = setTimeout(() => {
        if (document.hidden || sheet || stage.frozen) heroShow(effect); // nobody looks: stay and ask again later
        else heroNext();
    }, HERO_MS);
}

function heroNext() {
    const i = hero.order.indexOf(hero.effect);
    heroShow(hero.order[(i + 1) % hero.order.length]);
}

function heroStart() {
    const first = SHOW_FIRST.map((n) => effects.find((e) => e.name === n)).filter(Boolean);
    hero.order = first.length ? first : effects.slice(0, 8);
    hero.lamp = stage.add($('#hero-canvas'), document.documentElement, {close: true});
    turnable($('#hero-canvas'), hero.lamp);
    $('#hero-do').hidden = false;
    heroShow(hero.order[0]);
}

// A lamp seen from close up can be turned round with a finger, a mouse or the
// arrow keys: it is a cylinder, and there is something at its back.
function turnable(canvas, target) {
    let angle = 0, from = null;
    const turn = (a) => target.rotate(angle = a);
    canvas.addEventListener('pointerdown', (e) => {
        canvas.setPointerCapture(e.pointerId);
        from = {x: e.clientX, angle};
    });
    canvas.addEventListener('pointermove', (e) => {
        if (from) turn(from.angle + (e.clientX - from.x) / canvas.clientWidth * Math.PI);
    });
    for (const end of ['pointerup', 'pointercancel']) canvas.addEventListener(end, () => { from = null; });
    canvas.tabIndex = 0;
    canvas.title = 'Лампу можно повернуть';
    canvas.addEventListener('keydown', (e) => {
        const step = {ArrowLeft: -0.2, ArrowRight: 0.2}[e.key];
        if (!step) return;
        e.preventDefault();
        turn(angle + step);
    });
}

// ----------------------------------------------------------------- shelves --

const TAGS = {
    builtin: () => ['встроен', 'have'],
    ok: (s) => s.update ? ['есть обновление', 'new'] : ['установлен', 'have'],
    off: () => ['выключен после сбоя', 'bad'],
    repair: () => ['не запускается', 'bad'],
    free: (s) => [kb(s.flash), ''],
    show: (s) => [kb(s.flash), ''],
    noroom: (s) => [`${kb(s.flash)}, нет места`, 'dim'],
    unfit: (s) => [s.why === 'lamp' ? 'для другой лампы' : s.why === 'waiting' ? 'скоро для вашей лампы'
        : 'нужна новая прошивка', 'dim'],
};
const tagOf = (s) => TAGS[s.code](s);

function makeCard(effect) {
    const canvas = h('canvas', {'aria-hidden': 'true'});
    const tag = h('span', {class: 'tag'});
    const pick = h('button', {type: 'button', class: 'pick', hidden: true, onclick: () => togglePick(effect.id)});
    const el = h('li', {class: 'lamp'},
        h('a', {href: `#/${effect.slug}`, class: 'look'}, h('span', {class: 'stand'}, canvas),
            h('span', {class: 'label'}, h('span', {class: 'name'}, effect.name), tag)),
        pick);
    const view = stage.add(canvas, el);
    view.play(effect.id);
    return {effect, el, tag, pick, view};
}

function updateCard(c) {
    const s = at(c.effect), [text, tone] = tagOf(s);
    c.tag.textContent = text;
    c.tag.className = `tag ${tone}`;
    if (s.code !== 'free') picked.delete(c.effect.id);
    const on = picked.has(c.effect.id);
    c.pick.hidden = !(bridge && lamp && s.code === 'free');
    c.pick.disabled = !!busy;
    c.pick.setAttribute('aria-pressed', on);
    c.pick.setAttribute('aria-label', on ? `Убрать ${quoted(c.effect)} из выбранных` : `Выбрать ${quoted(c.effect)}`);
    c.pick.replaceChildren(icon(on ? 'check' : 'plus'));
    c.el.classList.toggle('picked', on);
}

const columns = () => +getComputedStyle($('#shelves')).getPropertyValue('--cols') || 2;

// Short categories stand side by side on one board, as they would in a shop;
// empty places keep the board going to the wall.
function pack(groups, cols) {
    const rest = [...groups], out = [];
    while (rest.length) {
        let left = cols;
        const line = [];
        for (let i = 0; i < rest.length;) {
            const n = rest[i].list.length;
            if (n <= left || (n > cols && left === cols)) {
                line.push(rest.splice(i, 1)[0]);
                left = n > cols ? 0 : left - n;
                if (!left) break;
            } else ++i;
        }
        for (const g of line) out.push({...g, span: Math.min(g.list.length, cols), blanks: 0});
        const last = out[out.length - 1];
        if (last.list.length > cols) last.blanks = (cols - last.list.length % cols) % cols;
        else {
            last.span += left;
            last.blanks = left;
        }
    }
    return out;
}

const inFilter = {
    all: () => true,
    mine: (e) => ['ok', 'off', 'repair'].includes(at(e).code),
    updates: (e) => at(e).update,
};

function renderShelves() {
    const pass = inFilter[filter] ?? ((e) => e.category === filter);
    const shown = effects.filter((e) => pass(e) && matches(e, query));
    const groups = [];
    for (const e of shown) {
        let g = groups.find((x) => x.name === e.category);
        if (!g) groups.push(g = {name: e.category, list: []});
        g.list.push(e);
    }
    const place = (name) => (CATEGORIES.indexOf(name) + 1) || 99;
    groups.sort((a, b) => place(a.name) - place(b.name));
    // What can be put on the lamp stands before what every lamp has anyway.
    for (const g of groups) g.list.sort((a, b) => a.builtin - b.builtin || a.name.localeCompare(b.name, 'ru'));
    $('#shelves').replaceChildren(...pack(groups, columns()).map((g, i) => {
        const id = `shelf-${i}`;
        const ul = h('ul', {'aria-labelledby': id}, g.list.map((e) => cards.get(e.id).el),
            Array.from({length: g.blanks}, () => h('li', {class: 'gap', 'aria-hidden': 'true'}, h('span', {class: 'stand'}, h('i')))));
        const section = h('section', {class: 'shelf'}, h('h2', {id}, g.name), ul);
        section.style.setProperty('--span', g.span);
        return section;
    }));
    const blank = $('#blank');
    blank.hidden = shown.length > 0;
    if (!shown.length) {
        blank.replaceChildren(h('p', {}, query ? `По запросу «${query}» ничего нет.`
            : filter === 'updates' ? 'Все эффекты на лампе свежие.' : 'На лампе пока только встроенные эффекты.'),
        h('button', {type: 'button', class: 'btn soft', onclick: () => {
            $('#search').value = query = '';
            setFilter('all');
        }}, 'Показать все эффекты'));
    }
}

function setFilter(name) {
    filter = name;
    renderChips();
    renderShelves();
    // From the middle of a long page the new choice would start out of sight.
    const top = $('#shelves').getBoundingClientRect().top + scrollY - $('#find').offsetHeight;
    if (scrollY > top) scrollTo({top});
}

function renderChips() {
    const updates = effects.filter(inFilter.updates).length;
    const have = CATEGORIES.filter((c) => effects.some((e) => e.category === c));
    for (const e of effects) if (!have.includes(e.category)) have.push(e.category);
    const list = [['all', 'Все'],
        ...(lamp && bridge ? [['mine', 'На лампе'], ...(updates ? [['updates', `Обновления: ${updates}`]] : [])] : []),
        ...have.map((c) => [c, c])];
    if (!list.some(([k]) => k === filter)) filter = 'all';
    const focused = document.activeElement?.dataset?.chip;
    $('#chips').replaceChildren(...list.map(([key, label]) => h('button', {type: 'button', class: 'chip',
        'data-chip': key, 'aria-pressed': String(key === filter), onclick: () => setFilter(key)}, label)));
    if (focused) $(`[data-chip="${CSS.escape(focused)}"]`)?.focus();
}

// ------------------------------------------------------------- on the lamp --

function chosen() {
    const list = [...picked].map(byId).filter(Boolean);
    const flash = list.reduce((n, e) => n + at(e).flash, 0);
    return {list, flash, short: lamp ? Math.max(0, flash - lamp.free) : 0};
}

function memory() {
    const want = chosen();
    const share = (b) => `${b / lamp.total * 100}%`;
    const bar = h('div', {class: 'mem-bar', role: 'img', 'aria-label':
        `Память лампы: система ${kb(lamp.firmware)}, эффекты ${kb(lamp.modules)}, свободно ${kb(lamp.free)}`});
    const part = (cls, bytes, title) => {
        if (!bytes) return;
        const el = h('i', {class: cls, title});
        el.style.width = share(bytes);
        bar.append(el);
    };
    part('m-sys', lamp.firmware, `Система: ${kb(lamp.firmware)}`);
    // Not one notch per effect: an effect is a hundredth of the bar.
    part('m-fx', lamp.modules, `Эффекты: ${kb(lamp.modules)}`);
    part(`m-want${want.short ? ' over' : ''}`, Math.min(want.flash, lamp.free), `Выбрано: ${kb(want.flash)}`);
    const key = (cls, label, bytes) => h('div', {class: cls}, h('dt', {}, label), h('dd', {}, kb(bytes)));
    return [bar, h('dl', {class: 'mem-key'}, key('k-sys', 'Система', lamp.firmware), key('k-fx', 'Эффекты', lamp.modules),
        want.flash ? key('k-want', 'Выбрано', want.flash) : null, key('k-free', 'Свободно', Math.max(0, lamp.free - want.flash)))];
}

const note = (tone, title, text, ...actions) => h('div', {class: `note ${tone}`},
    h('div', {}, h('strong', {}, title), text ? h('p', {}, text) : null), actions.length ? h('div', {class: 'note-do'}, actions) : null);
const act = (label, onclick, cls = 'btn small') => h('button', {type: 'button', class: cls, disabled: !!busy, onclick}, label);

function installedRow(m) {
    const e = byId(m.id), s = e ? at(e) : null;
    const state = s ? (s.code === 'ok' && !s.update ? null : tagOf(s))
        : m.state === 'ok' ? (effects.length ? ['не из магазина', 'dim'] : null) : [m.state === 'off' ? 'выключен после сбоя' : 'не запускается', 'bad'];
    return h('li', {},
        e ? h('a', {href: `#/${e.slug}`, class: 'row-name'}, m.name) : h('span', {class: 'row-name'}, m.name),
        state ? h('span', {class: `tag ${state[1]}`}, state[0]) : null,
        h('span', {class: 'row-size'}, kb(m.flash)),
        h('button', {type: 'button', class: 'btn text', disabled: !!busy, 'aria-label': `Удалить «${m.name}»`,
            onclick: () => remove(m.id)}, 'Удалить'));
}

function renderMine() {
    const box = $('#mine');
    box.hidden = !bridge;
    if (!bridge) return;
    const title = (...extra) => h('div', {class: 'mine-head'}, h('h2', {id: 'mine-title'}, 'На вашей лампе'), extra);
    if (!lamp) {
        box.replaceChildren(title(), silent
            ? note('bad', 'Лампа не отвечает', 'Проверьте, что она включена, а вы подключены к той же сети WiFi. Эффекты пока можно просто посмотреть.',
                act('Проверить снова', reconnect))
            : h('p', {class: 'wait'}, 'Спрашиваю лампу, что на ней стоит…'));
        return;
    }
    const own = [...lamp.list].filter((m) => m.state !== 'builtin').sort((a, b) => b.flash - a.flash || a.name.localeCompare(b.name, 'ru'));
    const off = own.filter((m) => m.state === 'off');
    const updates = effects.filter(inFilter.updates);
    const former = FORMER.map(fnv1a).map(byId).filter((e) => e && ['free', 'noroom'].includes(at(e).code));
    const formerSize = former.reduce((n, e) => n + at(e).flash, 0);
    const notes = [
        // Without an effect to blame the lamp sets them all aside until the next start.
        lamp.note && !off.length ? note('bad', 'Лампа сообщает', sentence(lamp.note)) : null,
        ...off.map((m) => note('bad', `«${m.name}» выключен`,
            'Лампа дважды подряд перезапустилась, когда он горел, поэтому больше его не включает. Остальные эффекты работают.',
            act('Включить снова', () => command('enable', [m.id], () => bridge.enable(m.id))),
            act('Удалить', () => remove(m.id), 'btn small soft'))),
        updates.length ? note('new', `Вышли обновления: ${updates.length}`,
            `${updates.slice(0, 4).map((e) => e.name).join(', ')}${updates.length > 4 ? ' и другие' : ''}. Ваши настройки сохранятся.`,
            act('Обновить всё', () => command('update', updates.map((e) => e.id), () => bridge.update()))) : null,
        lamp.dev ? note('', 'Включён режим разработчика',
            'Лампа принимает и эффекты без подписи магазина. Если вы их не пишете, выключите его в панели, в разделе «Система».') : null,
        lamp.error && !busy ? note('bad', 'Последняя установка не удалась', sentence(lamp.error)) : null,
    ].filter(Boolean);
    // Somebody who had the lamp before the store looks for these; somebody who
    // deleted them on purpose should not be asked at the top of the page.
    // «Прошивка» would tell a new owner nothing, so both read of a ready set.
    const some = former.slice(0, 3).map((e) => e.name).join(', ') + (former.length > 3 ? ` и ещё ${former.length - 3}` : '');
    const back = former.length ? note('', former.length === FORMER.length ? 'Начните с готового набора' : 'Из готового набора не хватает',
        former.length === FORMER.length ? `${some}. Займут ${kb(formerSize)}. Если эти эффекты у вас уже были, они вернутся.` : `${some}. Займут ${kb(formerSize)}.`,
        act(former.length === FORMER.length ? 'Поставить набор' : 'Поставить остальные', () => command('restore', former.map((e) => e.id), () => bridge.restore()), 'btn small soft')) : null;
    if (back && !own.length) notes.push(back);
    // As many as the shelves show: the lamp also counts its test pattern.
    const builtin = effects.filter((e) => lamp.builtin.has(e.id)).length;
    const visible = listOpen ? own : own.slice(0, LIST_SHORT);
    box.replaceChildren(title(h('p', {class: 'mine-free'}, 'свободно ', h('strong', {}, kb(lamp.free)))),
        ...memory(), h('div', {class: 'mine-body'}, notes.length ? h('div', {class: 'notes'}, notes) : null,
        own.length ? h('div', {class: 'installed'},
            h('h3', {}, 'Установленные эффекты'),
            h('p', {class: 'hint'}, 'Самые большие сверху. Вместе с эффектом удаляются и его настройки.'),
            h('ul', {}, visible.map(installedRow)),
            own.length > LIST_SHORT ? h('button', {type: 'button', class: 'btn text more', 'aria-expanded': String(listOpen),
                onclick: () => {
                    listOpen = !listOpen;
                    renderMine();
                    $('#mine .more')?.focus();
                }}, listOpen ? 'Свернуть список' : `Показать все: ${own.length}`) : null)
            : h('p', {class: 'hint'}, `Здесь появятся эффекты, которые вы поставите. Встроенные${builtin ? ` (их ${builtin})` : ''} уже есть и места не отнимают.`),
        own.length ? back : null));
}

// -------------------------------------------------------------- the orders --

function command(what, ids, send) {
    if (busy || !lamp) return;
    dismiss();
    busy = {what, ids, had: new Set(lamp.list.map((m) => m.id)), stage: 'ask', id: ids[0], share: 0, written: new Set()};
    send();
    heard();
    renderLamp();
    say('Подтвердите в окне лампы');
}

// Any word from the lamp's page puts the alarm off.
function heard() {
    clearTimeout(lostTimer);
    if (busy?.stage === 'ask') lostTimer = setTimeout(() => finish({ok: false, cancelled: true}), ASK_MS);
    else if (busy) lostTimer = setTimeout(() => finish({ok: false, lost: true}), LOST_MS);
}

const install = (ids) => command('install', ids, () => bridge.install(ids));
const remove = (id) => command('remove', [id], () => bridge.remove(id));

const sentence = (s) => s.charAt(0).toUpperCase() + s.slice(1) + (/[.!?…]$/.test(s) ? '' : '.');

// The lamp says what happened in a few words; the person needs what to do.
const ADVICE = [
    [/мест/i, 'Удалите с лампы то, что не нужно, и попробуйте ещё раз.'],
    [/подпис/i, 'Обновите страницу и попробуйте ещё раз. Без подписи магазина лампа эффекты не берёт.'],
    [/поврежд|sha|хеш/i, 'Файл испортился по дороге. Попробуйте ещё раз.'],
    [/другой лампы/i, 'Этот эффект собран для лампы другого вида.'],
    [/прошивк/i, 'Обновите прошивку в панели лампы, раздел «Система», и попробуйте ещё раз.'],
    [/парол|401/i, 'Откройте магазин заново из панели лампы: она попросит пароль.'],
    [/прерв|связ|сет|ответ/i, 'Проверьте, что лампа включена и WiFi рядом, и попробуйте ещё раз. Прежние эффекты целы.'],
];

function finish({ok, error = '', cancelled = false, lost = false}) {
    clearTimeout(lostTimer);
    if (!busy && ok) return;
    const {what, ids, had} = busy ?? {what: 'install', ids: [], had: new Set()};
    busy = null;
    const one = ids.length === 1 ? `«${nameOf(ids[0])}»` : null;
    if (ok) {
        if (what !== 'remove') picked.clear();
        const done = {
            install: one ? `${one} на лампе` : `Готово: ${plural(ids.length, 'эффект', 'эффекта', 'эффектов')} на лампе`,
            restore: 'Набор на лампе',
            update: 'Эффекты обновлены',
            enable: `${one} снова включён`,
            remove: `${one ?? 'Эффект'} удалён`,
        }[what];
        notice = {good: true, title: done, text: {install: 'Включить можно в панели лампы.', restore: 'Включить их можно в панели лампы.',
            enable: 'Если лампа опять начнёт перезапускаться, удалите его.'}[what] ?? ''};
        noticeTimer = setTimeout(dismiss, DONE_MS);
    } else if (lost) {
        notice = {title: 'Лампа перестала отвечать', text: 'Подождите минуту и проверьте, что она включена. То, что стояло на ней раньше, цело.', retry: true};
    } else if (cancelled || !error) {
        notice = {good: true, title: 'Ничего не изменилось', text: ''};
        noticeTimer = setTimeout(dismiss, DONE_MS / 2);
    } else {
        const [safe, again] = ['Прежние эффекты целы.', 'Попробуйте ещё раз.'];
        const advice = ADVICE.find(([re]) => re.test(error))?.[1] ?? (error.includes(safe) ? again : `${safe} ${again}`);
        // An error that already explains itself is not explained twice.
        notice = {title: {remove: 'Удалить не получилось', enable: 'Включить не получилось', update: 'Обновить не получилось'}[what]
            ?? 'Установить не получилось', text: error.length > 70 ? sentence(error) : `${sentence(error)} ${advice}`,
        tried: ['install', 'restore'].includes(what) ? ids.filter((id) => !had.has(id)) : []};
    }
    renderLamp();
    say(`${notice.title}. ${notice.text}`);
    // The lamp's window took the keyboard with it; without this Esc and Tab go nowhere.
    if (document.hasFocus()) return;
    window.focus();
    sheet?.title.focus({preventScroll: true});
}

// One effect of several refused does not undo the rest: the lamp's list, which
// comes after the result, says how many are there.
function countTried() {
    const {tried} = notice ?? {}, there = tried?.filter((id) => lamp.list.some((m) => m.id === id && m.state === 'ok')).length;
    if (there && there < tried.length) notice.title = `Установлено ${there} из ${tried.length}`;
}

function dismiss() {
    clearTimeout(noticeTimer);
    notice = null;
    renderDock();
}

function reconnect() {
    silent = false;
    dismiss();
    renderMine();
    bridge.hello();
}

function togglePick(id) {
    if (!picked.delete(id)) picked.add(id);
    dismiss();
    updateCard(cards.get(id));
    renderMine();
    renderSheetAction();
    const {list, flash} = chosen();
    say(list.length ? `Выбрано: ${list.length}, ${kb(flash)}` : 'Ничего не выбрано');
}

// The strip at the bottom: what is chosen, what is going on, how it ended. It
// follows the open sheet, or the sheet would cover it.
function renderDock() {
    ($('#sheet').open ? $('#sheet') : document.body).append(dock);
    const close = h('button', {type: 'button', class: 'round', onclick: dismiss}, icon('close'), h('span', {class: 'sr'}, 'Закрыть'));
    dock.className = 'dock';
    if (busy) {
        const steps = {
            ask: ['Подтвердите в окне лампы', 'Она спросит, прежде чем что-то менять.'],
            work: [`${{install: 'Ставлю', update: 'Обновляю', restore: 'Возвращаю', remove: 'Удаляю', enable: 'Включаю'}[busy.what]} «${nameOf(busy.id)}»`,
                'Не выключайте лампу.'],
            restart: ['Лампа перезапускается', 'Это несколько секунд: она погаснет и загорится снова.'],
        }[busy.stage];
        const bar = h('div', {class: `bar${busy.stage === 'work' && busy.share ? '' : ' unsure'}`, role: 'progressbar',
            'aria-label': steps[0], 'aria-valuemin': 0, 'aria-valuemax': 100,
            'aria-valuenow': busy.stage === 'work' ? Math.round(busy.share * 100) : null}, h('i'));
        bar.style.setProperty('--share', `${busy.share * 100}%`);
        dock.replaceChildren(h('div', {class: 'dock-text'}, h('strong', {}, steps[0]), h('span', {}, steps[1])), bar);
    } else if (notice) {
        dock.classList.add(notice.good ? 'good' : 'bad');
        dock.replaceChildren(...[
            h('div', {class: 'dock-text'}, h('strong', {}, notice.title), notice.text ? h('span', {}, notice.text) : null),
            notice.retry ? act('Проверить снова', reconnect) : null, close].filter(Boolean));
    } else if (picked.size && !$('#sheet').open) {
        const {list, flash, short} = chosen();
        dock.classList.toggle('bad', !!short);
        dock.replaceChildren(h('div', {class: 'dock-text'},
            h('strong', {}, `Выбрано: ${list.length}`),
            h('span', {}, short ? `Не хватает ${kb(short)}: лампа предложит, что удалить` : `Займут ${kb(flash)}`)),
        h('button', {type: 'button', class: 'btn', onclick: () => install(list.map((e) => e.id))}, 'Установить'),
        h('button', {type: 'button', class: 'round', onclick: () => {
            picked.clear();
            renderLamp();
        }}, icon('close'), h('span', {class: 'sr'}, 'Снять выбор')));
    } else {
        dock.replaceChildren();
    }
    dock.hidden = !dock.childElementCount;
    document.body.classList.toggle('docked', !dock.hidden);
}

function renderLamp() {
    for (const c of cards.values()) updateCard(c);
    renderMine();
    renderDock();
    renderSheetAction();
}

// --------------------------------------------------------- one effect, big --

const OFF_TEXT = 'Лампа выключила его: он горел, когда она дважды подряд перезапустилась. Остальные эффекты работают.';

function sheetAction(e) {
    const s = at(e);
    const button = (label, onclick, cls = 'btn') => h('button', {type: 'button', class: cls, disabled: !!busy, onclick}, label);
    const del = button('Удалить', () => remove(e.id), 'btn soft');
    const line = (t) => h('p', {}, t);
    if (!bridge) {
        return s.code === 'builtin' ? [line('Этот эффект есть в каждой лампе, ставить его не нужно.')]
            : [line(`Займёт на лампе ${kb(s.flash)}. Чтобы поставить, откройте панель своей лампы и нажмите «Магазин эффектов».`)];
    }
    if (!lamp) return [line(silent ? 'Лампа не отвечает, поэтому поставить эффект сейчас нельзя.' : 'Спрашиваю лампу…')];
    switch (s.code) {
        case 'builtin': return [line('Встроен в лампу: он уже есть, места для эффектов не занимает, удалить его нельзя.')];
        case 'ok': return s.update
            ? [line(`На лампе версия ${s.own.version}, вышла ${e.version}. Настройки сохранятся.`), button('Обновить', () => install([e.id])), del]
            : [line(`Стоит на лампе, занимает ${kb(s.flash)}. Если удалить, сотрутся и его настройки.`), del];
        case 'off': return s.update
            ? [line(`${OFF_TEXT} Вышла новая версия, начните с неё.`), button('Обновить', () => install([e.id])), del]
            : [line(OFF_TEXT), button('Включить снова', () => command('enable', [e.id], () => bridge.enable(e.id))), del];
        case 'repair': return [line(s.own.state === 'abi' ? 'Он собран для другой прошивки, и лампа его не запускает.'
            : 'Файл на лампе повреждён, и она его не запускает.'),
        s.build ? button('Поставить заново', () => install([e.id])) : null, del];
        // The lamp's page offers what to delete in the same step.
        case 'noroom': return [line(`Нужно ${kb(s.flash)}, а свободно ${kb(lamp.free)}. Лампа предложит, что удалить вместо него.`),
            button('Освободить место и установить', () => install([e.id]))];
        case 'unfit': return [line({lamp: 'Этот эффект собран для лампы другого вида.',
            firmware: 'Эффекту нужна прошивка новее. Обновите её в панели лампы, раздел «Система».',
            waiting: 'У вашей лампы прошивка новее, чем у этого эффекта. Его скоро соберут заново.'}[s.why])];
        default: {
            const on = picked.has(e.id);
            return [line(`Займёт ${kb(s.flash)}, после этого останется ${kb(lamp.free - s.flash)}.`),
                button('Установить', () => install([e.id])),
                button(on ? 'Убрать из выбранных' : 'Выбрать и смотреть дальше', () => {
                    togglePick(e.id);
                    if (!on) closeSheet();
                }, 'btn soft')];
        }
    }
}

function renderSheetAction() {
    if (!sheet) return;
    const had = sheet.action.contains(document.activeElement);
    sheet.action.replaceChildren(...sheetAction(sheet.effect).filter(Boolean));
    if (had) (sheet.action.querySelector('button:not(:disabled)') ?? sheet.title).focus();
}

function openSheet(effect) {
    const dialog = $('#sheet');
    if (sheet?.effect === effect) return;
    sheet?.lamp.remove();
    const canvas = h('canvas', {role: 'img', 'aria-label': `Лампа с эффектом ${quoted(effect)}`});
    const title = h('h2', {id: 'sheet-title', tabindex: -1}, effect.name);
    const action = h('div', {class: 'sheet-do'});
    const knobs = h('div', {class: 'knobs'});
    const view = stage.add(canvas, dialog, {close: true});
    const fill = () => knobs.replaceChildren(...controls(effect.params, {
        onSet: (p, v) => view.set(p.key, v), onPress: (p) => view.press(p.key)}));
    fill();
    const copied = h('span', {});
    dialog.replaceChildren(
        h('div', {class: 'sheet-lamp'}, canvas),
        h('div', {class: 'sheet-text'},
            title,
            h('p', {class: 'facts'}, `${effect.category} · ${effect.author} · версия ${effect.version}`),
            effect.description ? h('p', {class: 'about'}, effect.description) : null,
            action,
            previewFailed ? h('p', {class: 'about'}, 'Живая картинка в этом браузере не запустилась. На лампе эффект работает.') : null,
            effect.params.length && !previewFailed ? h('div', {class: 'try'},
                h('div', {class: 'try-head'}, h('h3', {}, 'Попробуйте'),
                    h('button', {type: 'button', class: 'btn text', onclick: () => {
                        fill();
                        view.play(effect.id);
                    }}, 'Вернуть как было')),
                h('p', {class: 'hint'}, 'Меняется только картинка здесь. На лампе эти же ручки есть в панели.'),
                knobs) : null,
            h('button', {type: 'button', class: 'btn text share', onclick: () => {
                copyLink(effect);
                copied.textContent = 'Ссылка скопирована';
                say('Ссылка скопирована');
            }}, icon('link'), 'Ссылка на эффект'), copied),
        h('button', {type: 'button', class: 'round sheet-close', onclick: closeSheet}, icon('close'), h('span', {class: 'sr'}, 'Закрыть')));
    sheet = {effect, lamp: view, action, title};
    if (!dialog.open) dialog.showModal();
    dialog.scrollTop = 0;
    title.focus({preventScroll: true});
    turnable(canvas, view);
    view.play(effect.id);
    stage.focus = view;
    renderSheetAction();
    renderDock();
    document.title = `${effect.name} · Магазин эффектов`;
}

// navigator.clipboard exists only on https, and the store may live on http.
function copyLink(effect) {
    const url = new URL(location.href);
    url.search = '';
    url.hash = `#/${effect.slug}`;
    const field = h('textarea', {class: 'sr'});
    field.value = url.href;
    $('#sheet').append(field);
    field.select();
    document.execCommand('copy');
    field.remove();
}

let cameFromShelf = false;

function closeSheet() {
    // Back undoes the tap that opened the sheet; a sheet opened by its link has
    // nothing to go back to.
    if (cameFromShelf) history.back();
    else {
        history.replaceState(null, '', location.pathname + location.search);
        route();
    }
}

function route() {
    const slug = decodeURIComponent(location.hash.replace(/^#\/?/, ''));
    const effect = effects.find((e) => e.slug === slug || String(e.id) === slug || e.name === slug);
    if (effect) return openSheet(effect);
    cameFromShelf = false;
    if (!sheet) return;
    const back = cards.get(sheet.effect.id)?.el.querySelector('a');
    sheet.lamp.remove();
    sheet = null;
    stage.focus = null;
    $('#sheet').close();
    $('#sheet').replaceChildren();
    document.title = 'Магазин эффектов для лампы';
    renderDock();
    back?.focus({preventScroll: true});
}

// ------------------------------------------------------------------- start --

function trouble(title, text) {
    document.body.classList.add('trouble');
    $('#shelves').replaceChildren();
    $('#blank').hidden = false;
    $('#blank').replaceChildren(h('h2', {}, title), h('p', {}, text),
        h('button', {type: 'button', class: 'btn', onclick: loadCatalog}, 'Попробовать снова'));
}

async function loadCatalog() {
    document.body.classList.remove('trouble');
    $('#blank').hidden = true;
    $('#shelves').replaceChildren(h('p', {class: 'wait'}, 'Расставляю лампы…'));
    let answer;
    try {
        answer = await fetch('catalog.json', {cache: 'no-cache'});
        if (!answer.ok) throw new Error(`HTTP ${answer.status}`);
    } catch (e) {
        console.warn('catalog', e);
        return trouble('Каталог не загрузился', navigator.onLine === false
            ? 'Нет интернета. Он нужен магазину; сама лампа и её эффекты работают и без него.'
            : 'Магазин сейчас не отвечает. С лампой и её эффектами всё в порядке, попробуйте через минуту.');
    }
    try {
        const catalog = readCatalog(await answer.json());
        effects = catalog.effects;
        $('#howto-room').hidden = !catalog.roomForAll;
    } catch (e) {
        console.warn('catalog', e);
        return e.code === 'newer' ? trouble('Магазин обновился', 'Эта страница осталась от прежней версии. Обновите её.')
            : trouble('Каталог не читается', 'Ошибка на стороне магазина, лампа тут ни при чём. Обычно это чинят быстро, загляните позже.');
    }
    if (!effects.length) return trouble('На полках пока пусто', 'Эффекты ещё не завезли.');
    for (const e of effects) cards.set(e.id, makeCard(e));
    $('#find').hidden = false;
    $('#howto').hidden = !!bridge;
    renderChips();
    renderShelves();
    renderLamp();
    heroStart();
    route();
}

async function loadLamps() {
    try {
        const {loadPreview} = await import('./preview.js');
        stage.setLib(await loadPreview('preview.wasm'));
    } catch (e) {
        // The shop still works: names, sizes and buttons do not need the picture.
        console.warn('preview', e);
        previewFailed = true;
        document.body.classList.add('no-preview');
    }
}

function renderPause() {
    const b = $('#pause'), label = stage.paused ? 'Оживить лампы' : 'Остановить лампы';
    b.replaceChildren(icon(stage.paused ? 'play' : 'pause'), h('span', {class: 'sr'}, label));
    b.title = label;
}

if (new URLSearchParams(location.search).get('lamp') === '1') {
    bridge = connect({
        onState(state) {
            lamp = state;
            silent = false;
            if (busy?.stage === 'restart') heard();
            if (notice?.retry) dismiss();
            countTried();
            if (effects.length) renderChips();
            if (['mine', 'updates'].includes(filter)) renderShelves();
            renderLamp();
        },
        onProgress({id, done, total}) {
            busy ??= {what: 'install', ids: [id], had: new Set(lamp?.list.map((m) => m.id)), written: new Set()};
            busy.id = id;
            // The lamp's page counts every effect from zero; the bar shows the whole
            // batch. After the last one the lamp restarts.
            if (total && done >= total) busy.written.add(id);
            const parts = busy.written.size + (busy.written.has(id) || !total ? 0 : done / total);
            busy.share = Math.min(1, parts / busy.ids.length);
            busy.stage = busy.share < 1 ? 'work' : 'restart';
            heard();
            renderDock();
        },
        onResult: finish,
        onSilent() {
            silent = true;
            renderMine();
            renderSheetAction();
        },
    });
    document.body.classList.toggle('with-lamp', !!bridge);
}

$('#pause').addEventListener('click', () => {
    stage.paused = !stage.paused;
    renderPause();
});
renderPause();
$('#hero-next').addEventListener('click', heroNext);
$('#hero-open').addEventListener('click', () => { location.hash = `#/${hero.effect.slug}`; });
$('#search').addEventListener('input', (e) => {
    query = e.target.value.trim();
    renderShelves();
});
$('#sheet').addEventListener('cancel', (e) => {
    e.preventDefault();
    closeSheet();
});
$('#sheet').addEventListener('click', (e) => e.target === e.currentTarget && closeSheet());
addEventListener('hashchange', (e) => {
    cameFromShelf ||= !new URL(e.oldURL).hash.slice(2);
    route();
});
let cols = 0;
addEventListener('resize', () => {
    if (effects.length && cols !== (cols = columns())) renderShelves();
});

renderMine();
loadCatalog();
loadLamps();
