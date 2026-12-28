// The previews' frames as files, for tools/wasm_check.py to compare with the
// host renderer's: node frames.mjs preview.wasm jobs.json
//
// All jobs of a batch run in one module, a frame each in turn, the way cards of
// a page do - so the comparison also shows that they do not touch each other.

import fs from 'node:fs';
import {loadPreview} from '../../store/site/preview.js';

const [wasmPath, jobsPath] = process.argv.slice(2);
const jobs = JSON.parse(fs.readFileSync(jobsPath));
const lib = await loadPreview('data:application/wasm;base64,' + fs.readFileSync(wasmPath, 'base64'));
const ids = new Map(lib.effects().map((e) => [e.name, e.id]));
const FRAME_MS = 1000 / 60;

for (let from = 0; from < jobs.length; from += 60) {
    const running = jobs.slice(from, from + 60).map((job) => {
        const {seed, brightness, text, time, sets, presses, frames} = job;
        const view = lib.create(ids.get(job.effect), {seed, brightness, text, time});
        for (const [key, value] of Object.entries(sets))
            if (!view.set(key, value)) throw new Error(`${job.effect}: ${key}=${value} refused`);
        return {job, view, frames, presses: [...presses], out: Buffer.alloc(frames * 768)};
    });
    const longest = Math.max(...running.map((r) => r.frames));
    for (let i = 0; i < longest; i++)
        for (const r of running) {
            if (i >= r.frames) continue;
            // As src/preview/main.cpp: a press fires before the first frame at
            // or after its moment.
            const nowMs = Math.round((i + 1) * FRAME_MS);
            while (r.presses.length && r.presses[0][1] <= nowMs) r.view.press(r.presses.shift()[0]);
            r.view.step(FRAME_MS);
            // The host writes the top row first.
            for (let y = 0; y < 16; y++) r.out.set(r.view.pixels.subarray(y * 48, y * 48 + 48), i * 768 + (15 - y) * 48);
        }
    for (const r of running) {
        fs.writeFileSync(r.job.out, r.out);
        r.view.free();
    }
}

// Time of a frame, step() as a page calls it, on this machine.
const bench = {};
for (const {name, id} of lib.effects()) {
    const view = lib.create(id, {seed: 1, time: 1767616496000});
    view.skip(2000);
    let best = Infinity;
    for (let block = 0; block < 8; block++) {
        const t0 = performance.now();
        for (let i = 0; i < 150; i++) view.step(FRAME_MS);
        best = Math.min(best, (performance.now() - t0) / 150);
    }
    bench[name] = best * 1000;
    view.free();
}
console.log(JSON.stringify({effects: lib.effects(), bench}));
