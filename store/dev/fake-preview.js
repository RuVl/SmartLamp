// Stands in for preview.js while there is no preview.wasm (tools/wasm.py makes
// it): the same interface, made-up pictures. `frames/<id>.bin`, when the
// harness has them (dev/record.py), are real ones: 16x16 RGB, 20 a second.

const PALETTES = {
    'Пламя': [[12, 2, 0], [150, 34, 2], [255, 120, 14], [255, 200, 90]],
    'Вода': [[0, 6, 20], [0, 40, 90], [10, 110, 150], [150, 220, 230]],
    'Небо': [[4, 5, 24], [16, 60, 80], [40, 190, 120], [150, 90, 210]],
    'Сцены': [[6, 6, 22], [30, 26, 60], [120, 60, 40], [255, 180, 90]],
    'Свет': [[70, 24, 4], [170, 70, 14], [255, 140, 40], [255, 200, 120]],
};

export async function loadPreview() {
    const catalog = await (await fetch('catalog.json')).json();
    const byId = new Map(catalog.effects.map((e) => [e.id, e]));
    return {
        effects: () => [...byId.values()],
        create(id) {
            const e = byId.get(id);
            if (!e) throw new Error(`no effect ${id}`);
            const pixels = new Uint8Array(768), stops = PALETTES[e.category] ?? PALETTES['Сцены'];
            const p = {speed: 40};
            let t = id % 1000, flash = 0, real = null;
            fetch(`frames/${id}.bin`).then(async (r) => { if (r.ok) real = new Uint8Array(await r.arrayBuffer()); });
            const wave = (x, y) => (Math.sin(x * Math.PI / 4 + t * .7) + Math.sin(y * .5 - t * 1.3 + Math.sin(x * Math.PI / 8 - t * .4) * 2)
                + Math.sin(x * Math.PI / 8 + y * .3 + t * .5)) / 6 + .5;
            return {
                pixels,
                set(key, value) { p[key] = value; },
                press() { flash = 1; },
                step(ms) {
                    t += ms / 1000 * (Number(p.speed) || 40) / 40;
                    flash = Math.max(0, flash - ms / 1500);
                    if (real?.length) {
                        const f = Math.floor(t * 20) % (real.length / 768);
                        pixels.set(real.subarray(f * 768, f * 768 + 768));
                        return;
                    }
                    for (let y = 0; y < 16; ++y) for (let x = 0; x < 16; ++x) {
                        const v = Math.max(0, Math.min(2.99, (wave(x, y) * (e.category === 'Пламя' ? 1.5 - y / 13 : 1) + flash * .5) * 3));
                        const a = stops[v | 0], b = stops[(v | 0) + 1], k = v % 1;
                        for (let c = 0; c < 3; ++c) pixels[(y * 16 + x) * 3 + c] = a[c] + (b[c] - a[c]) * k;
                    }
                },
                free() {},
            };
        },
    };
}
