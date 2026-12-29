// node --test store/test/
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';

import {fnv1a, FORMER, kb, matches, pack, plural, readCatalog, readLamp, slugOf, standing, unpack} from '../site/catalog.js';

const sample = JSON.parse(readFileSync(new URL('../dev/catalog.sample.json', import.meta.url)));
const {effects} = readCatalog(sample);
const byName = (name) => effects.find((e) => e.name === name);
const embers = byName('Угли'), fire = byName('Огонь');

const lampWith = (list = [], extra = {}) => readLamp({target: 1, format: 2, abi: 1, exports: 77, arena: 1536, matrix: [16, 16, 1],
    fw: '2.1.0', dev: false, firmware: 600 * 1024, modules: 0, free: 400 * 1024, builtin: [fire.id], list, ...extra});
const own = (e, extra) => ({id: e.id, size: 3000, flash: 4096, version: e.version, name: e.name, state: 'ok', ...extra});

test('ids are the lamp\'s own', () => {
    for (const e of effects) assert.equal(fnv1a(e.name), e.id);
    for (const name of FORMER) assert.ok(byName(name), name);
});

test('links are readable and unique', () => {
    assert.equal(slugOf('Северное сияние'), 'severnoe-siyanie');
    assert.equal(slugOf('Шум 3D'), 'shum-3d');
    assert.equal(new Set(effects.map((e) => e.slug)).size, effects.length);
});

test('a bad entry is left out, a bad catalogue is refused', () => {
    const {effects: read, skipped} = readCatalog({schema: 1, effects: [null, {id: 'x', name: 'A'}, {id: 5, name: 'Б', category: 'Свет'},
        {...sample.effects[0], params: [{key: 'a', kind: 'laser'}, {key: 'b', kind: 'slider', min: 3, max: 3}, {key: 'c', kind: 'slider', min: 1, max: 9, def: 2}]},
        sample.effects[0]]});
    assert.equal(read.length, 1);
    assert.equal(skipped, 4);
    assert.deepEqual(read[0].params.map((p) => p.key), ['c']);
    for (const bad of [null, [], {}, {effects: 1}, {effects: [1, 2]}]) assert.throws(() => readCatalog(bad), {code: 'broken'});
    assert.throws(() => readCatalog({schema: 2, effects: []}), {code: 'newer'});
    assert.equal(readCatalog({schema: 1, effects: []}).effects.length, 0);
});

test('that everything fits is said only when it is so', () => {
    const fits = (size) => readCatalog({schema: 1, effects: sample.effects, firmware: size && {size}}).roomForAll;
    const sum = effects.reduce((n, e) => n + (e.builds[0]?.flash ?? 0), 0);
    assert.equal(fits(0xff000 - sum), true);
    assert.equal(fits(0xff000 - sum + 1), false);
    assert.equal(fits(null), false);
});

test('only a lamp\'s answer is taken for one', () => {
    for (const bad of [null, 'x', {}, {list: []}, {list: 1, free: 5}]) assert.equal(readLamp(bad), null);
    const lamp = lampWith([own(embers), {id: -1, name: 'x'}, null, {id: 9, size: 5000, state: 'ok'}]);
    assert.deepEqual(lamp.list.map((m) => [m.id, m.flash, m.name]), [[embers.id, 4096, 'Угли'], [9, 8192, 'Без имени']]);
});

test('what can be done with an effect', () => {
    const code = (lamp, e = embers) => standing(e, lamp).code;
    assert.equal(code(null), 'show');
    assert.equal(code(null, fire), 'builtin');
    assert.equal(code(lampWith()), 'free');
    assert.equal(code(lampWith(), fire), 'builtin');
    assert.equal(code(lampWith([own(embers)])), 'ok');
    assert.equal(standing(embers, lampWith([own(embers)])).update, false);
    assert.equal(standing(embers, lampWith([own(embers, {version: 0})])).update, true);
    assert.equal(code(lampWith([own(embers, {state: 'off'})])), 'off');
    for (const state of ['abi', 'broken']) assert.equal(code(lampWith([own(embers, {state})])), 'repair');
    assert.equal(code(lampWith([own(embers, {state: 'builtin'})])), 'builtin');
    assert.equal(code(lampWith([], {free: 4000})), 'noroom');
});

test('a build that does not fit the lamp is not offered', () => {
    const why = (extra) => standing(embers, lampWith([], extra)).why;
    assert.equal(why({target: 2}), 'lamp');
    assert.equal(why({matrix: [32, 8, 0]}), 'lamp');
    assert.equal(why({abi: 0}), 'firmware');
    assert.equal(why({exports: 60}), 'firmware');
    assert.equal(why({arena: 100}), 'firmware');
    assert.equal(why({abi: 2}), 'waiting');
    // Built into the newest firmware, but not into this lamp's.
    assert.equal(standing(fire, lampWith([], {builtin: []})).why, 'firmware');
    // Several builds: the fitting one wins.
    const both = {...embers, builds: [{...embers.builds[0], target: 2, flash: 1}, embers.builds[0]]};
    assert.equal(standing(both, lampWith()).build.target, 1);
});

test('defaults come packed or readable', () => {
    const p = (kind, def, min = 0, max = 100) => ({kind, def, min, max});
    assert.equal(unpack(p('color', 0xF800)), '#ff0000');
    assert.equal(unpack(p('color', '#FF6100')), '#ff6100');
    assert.deepEqual(unpack(p('range', '15..21', 12, 26)), [15, 21]);
    assert.deepEqual(unpack(p('range', 21 << 8 | 15, 12, 26)), [15, 21]);
    assert.deepEqual(unpack(p('joystick', '60,-20')), [60, -20]);
    assert.deepEqual(unpack(p('joystick', 60 << 8 | 236)), [60, -20]);
    assert.equal(pack(p('range'), [15, 21]), '15..21');
    assert.equal(pack(p('joystick'), [60, -20]), '60,-20');
});

test('words', () => {
    assert.equal(kb(4096), '4\u00a0КБ');
    assert.equal(kb(1536), '1,5\u00a0КБ');
    assert.deepEqual([1, 2, 5, 11, 21, 112].map((n) => plural(n, 'эффект', 'эффекта', 'эффектов')),
        ['1 эффект', '2 эффекта', '5 эффектов', '11 эффектов', '21 эффект', '112 эффектов']);
    assert.ok(matches(byName('Костёр'), ' костер'));
    assert.ok(matches(embers, 'пламя'));
    assert.ok(!matches(embers, 'кит'));
});
