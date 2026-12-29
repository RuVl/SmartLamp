// The lamp as it looks: a frosted tube on a table, lit by a 16x16 frame.
//
//     const lamp = mountLamp(canvas, {scene: 'none'});
//     lamp.draw(pixels);      // 16*16*3 bytes, row 0 at the bottom (preview.js)
//     lamp.rotate(0.4);       // radians; the front moves to the right
//     lamp.dispose();
//
// The picture is the simulator's (src/sim/index.html): the same measured light
// (docs/sim-calibration.md), camera, table and exposure; off the table it also
// gets a little light of the page's room (ROOM_LIGHT). What differs is how it is
// drawn, because a page shows dozens of lamps and a browser gives it about
// sixteen WebGL contexts. All lamps share one hidden context: the lamps drawn in
// one turn are laid side by side on its canvas and copied to their own, which
// are plain 2D canvases. And the light is worked out in small textures: it is
// far smoother than a screen pixel, only the outline has to be sharp.
//
// Without WebGL2 the same light is summed on the processor, on a coarser grid.
//
// Light is linear until display(); millimetres throughout; the lamp stands on
// y = 0 and column x faces the angle (x + 0.5 - 8) / 16 of a turn from +z, so
// the seam x = 15 | 0 is at the back.

// ---------------------------------------------------------- the measured lamp --
// Written by tools/camcal.py fit, here and into the simulator's page at once.
// What each table means is explained there. Do not hand-tune.
const LAMP = /*camcal:model*/{"halo": [1.0, 0.99938, 0.99749, 0.99425, 0.98951, 0.98311, 0.97487, 0.96462, 0.95221, 0.93757, 0.92069, 0.90162, 0.8805, 0.85756, 0.83304, 0.80724, 0.78044, 0.75291, 0.72487, 0.69649, 0.66787, 0.63907, 0.61012, 0.58102, 0.5518, 0.52249, 0.49317, 0.46397, 0.43506, 0.40665, 0.37896, 0.35223, 0.32665, 0.30242, 0.27966, 0.25845, 0.23884, 0.22081, 0.20431, 0.18925, 0.17556, 0.16311, 0.15182, 0.14158, 0.13231, 0.12393, 0.11637, 0.10957, 0.10347, 0.09801, 0.09315, 0.08883, 0.085, 0.0816, 0.0786, 0.07594, 0.07358, 0.07147, 0.06956, 0.06784, 0.06625, 0.06476, 0.06336, 0.06202, 0.06072, 0.05943, 0.05814, 0.05685, 0.05552, 0.05416, 0.05275, 0.05128, 0.04974, 0.04812, 0.04642, 0.04462, 0.04274, 0.04076, 0.03871, 0.03659, 0.03441, 0.0322, 0.02998, 0.02778, 0.02561, 0.02352, 0.02151, 0.01963, 0.01789, 0.0163, 0.01488, 0.01364, 0.01256, 0.01166, 0.0109, 0.0103, 0.00981, 0.00944, 0.00916, 0.00895, 0.00879, 0.00869, 0.00861, 0.00856, 0.00853, 0.00851, 0.00849, 0.00849, 0.00848, 0.00848, 0.00847, 0.00847, 0.00846, 0.00846, 0.00845, 0.00843, 0.00841, 0.00838, 0.00835, 0.0083, 0.00824, 0.00817, 0.00808, 0.00797, 0.00785, 0.00771, 0.00755, 0.00738, 0.00719, 0.00699, 0.00678, 0.00655, 0.00632, 0.00609, 0.00585, 0.00561, 0.00537, 0.00513, 0.00491, 0.00468, 0.00447, 0.00427, 0.00408, 0.00391, 0.00375, 0.0036, 0.00347, 0.00335, 0.00325, 0.00316, 0.00307, 0.003, 0.00294, 0.00288, 0.00282, 0.00277, 0.00272, 0.00268, 0.00264, 0.0026, 0.00256, 0.00253, 0.0025, 0.00247, 0.00244, 0.0], "core": [53.4816, 53.3714, 53.0421, 52.4979, 51.7457, 50.7953, 49.6589, 48.3515, 46.8902, 45.2941, 43.5839, 41.7812, 39.9078, 37.9858, 36.0362, 34.0793, 32.1336, 30.2157, 28.3403, 26.5198, 24.7642, 23.0816, 21.4777, 19.9566, 18.5203, 17.1695, 15.9037, 14.7214, 13.6202, 12.5971, 11.6487, 10.7713, 9.9609, 9.2134, 8.5246, 7.8904, 7.3066, 6.7693, 6.2746, 5.8189, 5.3986, 5.0106, 4.652, 4.3201, 4.0124, 3.7268, 3.4614, 3.2145, 2.9844, 2.77, 2.57, 2.3834, 2.2093, 2.0469, 1.8954, 1.7541, 1.6223, 1.4995, 1.3849, 1.278, 1.1783, 1.0853, 0.9985, 0.9176, 0.8422, 0.772, 0.7069, 0.6464, 0.5904, 0.5385, 0.4905, 0.446, 0.4048, 0.3666, 0.3313, 0.2985, 0.2682, 0.2402, 0.2144, 0.1909, 0.1695, 0.1501, 0.1326, 0.1169, 0.103, 0.0905, 0.0794, 0.0695, 0.0606, 0.0527, 0.0456, 0.0392, 0.0334, 0.0282, 0.0235, 0.0194, 0.0], "shade": [1.0, 0.949, 0.898, 0.847, 0.797, 0.746, 0.695, 0.644, 0.593, 0.542, 0.532, 0.534, 0.535, 0.536, 0.538, 0.539, 0.54, 0.542, 0.543, 0.549, 0.559, 0.569, 0.579, 0.589, 0.599, 0.609, 0.619, 0.629, 0.638, 0.645, 0.653, 0.66, 0.668, 0.675, 0.683, 0.69, 0.698, 0.705, 0.711, 0.717, 0.723, 0.729, 0.735, 0.741, 0.747, 0.753, 0.758, 0.762, 0.765, 0.768, 0.771, 0.774, 0.777, 0.78, 0.783, 0.786, 0.786, 0.786, 0.786, 0.785, 0.785, 0.784, 0.784, 0.783, 0.783, 0.783, 0.785, 0.786, 0.788, 0.789, 0.791, 0.792, 0.794, 0.795, 0.796, 0.794, 0.793, 0.791, 0.79, 0.788, 0.787, 0.786, 0.784, 0.783, 0.779, 0.775, 0.771, 0.767, 0.763, 0.759, 0.755, 0.751, 0.747, 0.76, 0.776, 0.793, 0.809, 0.825, 0.842, 0.858, 0.874, 0.89], "haloStretch": 1.25, "coreFalloff": 1.5, "ledRadius": 27.1, "shadeRadius": 50.0, "row0": 26.4, "shadeHeight": 202.8}/*camcal:end*/;
const ROW_PITCH = 10;
const TAU = 2 * Math.PI;
const COL = TAU / 16;

// LED RGB -> sRGB, from the WS2812B's chromaticities: see the simulator's page.
const LED_TO_SRGB = (() => {
    const prim = [[0.69, 0.31], [0.17, 0.72], [0.14, 0.06]];
    const mcd = [550, 1400, 250];
    const total = mcd[0] + mcd[1] + mcd[2];
    const cols = prim.map(([x, y], i) => [x / y, 1, (1 - x - y) / y].map((v) => v * mcd[i] / total));
    const xyzToSrgb = [[3.2406, -1.5372, -0.4986], [-0.9689, 1.8758, 0.0415], [0.0557, -0.2040, 1.0570]];
    const m = xyzToSrgb.map((r) => cols.map((c) => r[0] * c[0] + r[1] * c[1] + r[2] * c[2]));
    const peak = Math.max(...m.map((r) => r[0] + r[1] + r[2]));
    return m.map((r) => r.map((v) => v / peak));
})();

// Light of a byte on the strip, 0..1: every channel loses about a step, and the
// first two bytes are measured. The firmware's core::toStrip() is the inverse.
const LEVELS = [
    {low: [0, 0.14, 0.86], loss: 1.2},
    {low: [0, 0.27, 1.03], loss: 1.0},
    {low: [0, 0.2, 1.0], loss: 1.0},
].map(({low, loss}) => Float32Array.from({length: 256}, (_, v) => (v < low.length ? low[v] : v - loss) / 255));

/** Bytes for the strip -> linear light on the display's primaries, RGBA per LED. */
function ledLight(pixels, out) {
    const [mr, mg, mb] = LED_TO_SRGB;
    for (let i = 0, p = 0, o = 0; i < 256; i++, p += 3, o += 4) {
        const r = LEVELS[0][pixels[p]], g = LEVELS[1][pixels[p + 1]], b = LEVELS[2][pixels[p + 2]];
        out[o] = mr[0] * r + mr[1] * g + mr[2] * b;
        out[o + 1] = mg[0] * r + mg[1] * g + mg[2] * b;
        out[o + 2] = mb[0] * r + mb[1] * g + mb[2] * b;
        out[o + 3] = 1;
    }
}

const wrapAngle = (a) => a - TAU * Math.floor(a / TAU + 0.5);
const columnAngle = (x) => (x + 0.5 - 8) * COL;
const rowHeight = (y) => LAMP.row0 + ROW_PITCH * y;

function lookUp(table, i) {
    const i0 = Math.floor(i);
    return i0 + 1 >= table.length ? 0 : table[i0] + (table[i0 + 1] - table[i0]) * (i - i0);
}

const shadeAt = (z) => lookUp(LAMP.shade, Math.min(Math.max(z, 0), LAMP.shadeHeight - 2) / 2);

// The light of one LED at a point of the tube, seen along d. The shader below
// has the same two formulas; this is for the fallback and for the unit.
function haloWeight(phi, z, x, y) {
    const ds = wrapAngle(phi - columnAngle(x)) * LAMP.shadeRadius / LAMP.haloStretch;
    return shadeAt(z) * lookUp(LAMP.halo, Math.hypot(ds, z - rowHeight(y)));
}

function coreWeight(p, d, spin, x, y) {
    const a = columnAngle(x) + spin, nx = Math.sin(a), nz = Math.cos(a);
    const facing = -(nx * d[0] + nz * d[2]);
    if (facing <= 0) return 0;
    const v = [nx * LAMP.ledRadius - p[0], rowHeight(y) - p[1], nz * LAMP.ledRadius - p[2]];
    const along = v[0] * d[0] + v[1] * d[1] + v[2] * d[2];
    const rho = Math.hypot(v[0] - along * d[0], v[1] - along * d[1], v[2] - along * d[2]);
    return lookUp(LAMP.core, rho * 4) * facing ** LAMP.coreFalloff;
}

// The unit of light: a full white frame at an LED of the middle row, straight on.
const NORM = (() => {
    const a = columnAngle(8), z = rowHeight(8);
    const p = [Math.sin(a) * LAMP.shadeRadius, z, Math.cos(a) * LAMP.shadeRadius];
    const d = [-Math.sin(a), 0, -Math.cos(a)];
    let s = 0;
    for (let y = 0; y < 16; y++)
        for (let x = 0; x < 16; x++) s += haloWeight(a, z, x, y) + coreWeight(p, d, 0, x, y);
    return 1 / s;
})();

// ----------------------------------------------------------------- the lid --
// The shade is closed on top with the same frosted plastic. The calibration camera
// stood level with the lid and never saw it, so LID_LEVEL is an estimate, not a
// measurement (docs/sim-calibration.md). The simulator's page has the same
// numbers; tools/wasm_check.py model compares them. What the photographs do show
// is the rounded edge: the wall's light runs on into the lid without a dark band.
// The rest is geometry: the lid is lit by what the wall scatters back into the
// tube, and with the matrix in the way it sees the upper rows best and the lowest
// hardly at all.
const LID_LEVEL = 2;    // the lid's mean light over that of the wall's upper end, all LEDs alike
const LID_REACH = 42.5; // mm down the matrix for a row's share to fall e times
const LID_SPREAD = 1.5; // how much an LED prefers its own side of the lid; 0 is not at all
const LID_RIM = 10;     // mm from the edge over which the wall's light takes over

// What a row adds at the middle of the lid, in the halo's unit.
const LID_ROWS = (() => {
    const rows = Array.from({length: 16}, (_, y) => Math.exp((rowHeight(y) - LAMP.shadeHeight) / LID_REACH));
    let wall = 0, lid = 0;
    for (let y = 0; y < 16; y++)
        for (let x = 0; x < 16; x++) {
            wall += haloWeight(0, LAMP.shadeHeight, x, y);
            // The circle that halves the lid's area stands for its mean.
            lid += rows[y] * Math.exp(LID_SPREAD * Math.SQRT1_2 * Math.cos(columnAngle(x)));
        }
    return rows.map((w) => w * LID_LEVEL * wall / lid);
})();

/** Light of the matrix on the lid by column, RGB each: what the shader needs of it. */
function lidColumns(leds, out) {
    out.fill(0);
    for (let i = 0; i < 256; i++)
        for (let k = 0; k < 3; k++) out[(i & 15) * 3 + k] += leds[i * 4 + k] * LID_ROWS[i >> 4];
    return out;
}

// The light of one LED on the lid, r mm from its middle; for the fallback.
function lidWeight(phi, r, x, y) {
    const t = Math.min(Math.max((r - LAMP.shadeRadius) / LID_RIM + 1, 0), 1), edge = t * t * (3 - 2 * t);
    const inner = LID_ROWS[y] * Math.exp(LID_SPREAD * r / LAMP.shadeRadius * Math.cos(phi - columnAngle(x)));
    return inner * (1 - edge) + haloWeight(phi, LAMP.shadeHeight, x, y) * edge;
}

// A page draws the wall behind a lamp lit by it, and above the matrix there is
// nothing in the shade to hide that wall: its light comes through the plastic.
// In nearly all the photographs the shade's end is no darker than what is behind
// it; without this it was the darkest thing on the page. An estimate by eye, as LID_LEVEL is.
// The lamp on the simulator's table stands in the dark and has none.
const ROOM_LIGHT = 0.04; // of the frame's mean light, at the upper end and on the lid
const ROOM_FROM = rowHeight(12); // from below the matrix's end, or a dark belt is left between

function roomShare(z) {
    const t = Math.min(Math.max((z - ROOM_FROM) / (LAMP.shadeHeight - ROOM_FROM), 0), 1);
    return t * t * (3 - 2 * t);
}

// Linear light -> a display byte: the exposure stands in for an eye used to a
// dark room, with a soft knee at the bright end.
function encode(c) {
    c = Math.min(Math.max(c, 0), 1);
    return 255 * (c <= 0.0031308 ? 12.92 * c : 1.055 * c ** (1 / 2.4) - 0.055);
}

function display(v, exposure) {
    const e = exposure * Math.max(v, 0);
    return encode(e * (1 + e / (exposure * exposure)) / (1 + e));
}

/** Mean light of the frame: what the lamp throws on the table. */
function spill(leds) {
    const s = [0, 0, 0];
    for (let i = 0; i < 1024; i += 4) for (let k = 0; k < 3; k++) s[k] += leds[i + k] / 256;
    return s;
}

// ------------------------------------------------------------------ the scene --
const EYE = [0, 230, 620];
const TARGET = [0, 100, 0];
const FOV = 35 * Math.PI / 180;
const VIEW_ASPECT = 420 / 520; // of the simulator's window; a narrower one steps back
const TABLE_Y = -0.5;
const TABLE_HALF = 800;
const LAMP_CANDELA = 40000; // of the light that stands in for the lamp, mm^2 included
const AMBIENT = 0.15;
const BACKGROUND = [0x0a, 0x0a, 0x0d].map((v) => v / 255);
const TABLE_COLOR = [0x4a, 0x46, 0x50].map((v) => ((v / 255 + 0.055) / 1.055) ** 2.4);

/** Camera axes and the half-size of the picture at distance 1. */
function cameraFor(width, height, zoom) {
    const f = [0, 1, 2].map((i) => TARGET[i] - EYE[i]);
    const len = Math.hypot(...f);
    const forward = f.map((v) => v / len);
    // The eye is straight in front, so "right" is +x.
    const up = [0, -forward[2], forward[1]];
    const aspect = width / height;
    const tan = Math.tan(FOV / 2) * Math.max(1, VIEW_ASPECT / aspect) / zoom;
    return {forward, up, half: [tan * aspect, tan]};
}

// ---------------------------------------------------------------------- WebGL --
const num = (v) => v.toFixed(5);
const KERNEL = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform sampler2D uLeds;    // 16 x 16, linear light per LED
uniform sampler2D uTables;  // rows: halo, core, shade
uniform float uSpin;
uniform vec3 uEye;
const float PI = 3.14159265;
const float TAU = 6.28318531;
const float COL = TAU / 16.0;
const float SHADE_R = ${num(LAMP.shadeRadius)};
const float SHADE_H = ${num(LAMP.shadeHeight)};
const float LED_R = ${num(LAMP.ledRadius)};
const float ROW0 = ${num(LAMP.row0)};
const float ROW_PITCH = ${num(ROW_PITCH)};

float wrapAngle(float a) { return a - TAU * floor(a / TAU + 0.5); }
float columnAngle(float x) { return (x + 0.5 - 8.0) * COL; }
float rowHeight(float y) { return ROW0 + ROW_PITCH * y; }
vec3 led(int x, int y) { return texelFetch(uLeds, ivec2(x, y), 0).rgb; }
float table(int row, float i) {
    int i0 = int(i);
    return mix(texelFetch(uTables, ivec2(i0, row), 0).r, texelFetch(uTables, ivec2(i0 + 1, row), 0).r, i - float(i0));
}
`;

// A triangle over the whole viewport.
const VERTEX = `#version 300 es
out vec2 vUv;
void main() {
    vUv = vec2(float((gl_VertexID & 1) * 2), float(gl_VertexID & 2));
    gl_Position = vec4(vUv * 2.0 - 1.0, 0.0, 1.0);
}`;

// The light the plastic scatters, over the whole tube unrolled; the tube's own
// response by height has sharp rims and is applied later.
const HALO_PASS = KERNEL + `
in vec2 vUv;
out vec4 outColor;
void main() {
    float phi = (vUv.x * 16.0 - 8.0) * COL, z = vUv.y * SHADE_H;
    vec3 s = vec3(0.0);
    for (int y = 0; y < 16; y++) {
        float dz = z - rowHeight(float(y));
        for (int x = 0; x < 16; x++) {
            float ds = wrapAngle(phi - columnAngle(float(x))) * SHADE_R / ${num(LAMP.haloStretch)};
            float rho = length(vec2(ds, dz));
            if (rho < ${num(LAMP.halo.length - 2)}) s += led(x, y) * table(0, rho);
        }
    }
    outColor = vec4(s, 1.0);
}`;

// The LEDs seen through the plastic from uEye, over the half of the tube that
// faces it.
const CORE_PASS = KERNEL + `
in vec2 vUv;
out vec4 outColor;
void main() {
    float phi = atan(uEye.x, uEye.z) + (vUv.x - 0.5) * PI;
    vec3 p = vec3(sin(phi) * SHADE_R, vUv.y * SHADE_H, cos(phi) * SHADE_R);
    vec3 d = normalize(p - uEye);
    // The line's hit on the matrix, or its nearest approach to the axis when it
    // passes beside: only the LEDs around it reach.
    float a = max(dot(d.xz, d.xz), 1e-6), b = dot(p.xz, d.xz);
    float disc = b * b - a * (dot(p.xz, p.xz) - LED_R * LED_R);
    vec3 q = p + d * (disc > 0.0 ? (-b - sqrt(disc)) / a : -b / a);
    int cx = int(floor((atan(q.x, q.z) - uSpin) / COL + 8.0));
    int cy = int(floor((q.y - ROW0) / ROW_PITCH + 0.5));
    vec3 s = vec3(0.0);
    for (int dy = -3; dy <= 3; dy++) {
        int y = cy + dy;
        if (y < 0 || y > 15) continue;
        for (int dx = -5; dx <= 5; dx++) {
            int x = (cx + dx) & 15;
            float ang = columnAngle(float(x)) + uSpin;
            vec3 n = vec3(sin(ang), 0.0, cos(ang));
            float facing = -dot(n, d);
            if (facing <= 0.0) continue;
            vec3 v = vec3(n.x * LED_R, rowHeight(float(y)), n.z * LED_R) - p;
            float rho = length(v - dot(v, d) * d);
            if (rho < ${num((LAMP.core.length - 2) / 4)})
                s += led(x, y) * table(1, rho * 4.0) * pow(facing, ${num(LAMP.coreFalloff)});
        }
    }
    outColor = vec4(s, 1.0);
}`;

const SCENE_PASS = KERNEL + `
uniform sampler2D uHaloMap;
uniform sampler2D uCoreMap;
uniform vec3 uForward;
uniform vec3 uUp;
uniform vec2 uHalf;
uniform vec2 uPixel;       // one screen pixel in vUv
uniform float uExposure;
uniform vec3 uGlow;        // the lamp as a point light, candela
uniform bool uTable;
uniform vec3 uLid[16];     // lidColumns()
uniform vec3 uRoom;        // the lit room seen through the end of the shade
in vec2 vUv;
out vec4 outColor;

float encode(float c) {
    c = clamp(c, 0.0, 1.0);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}
vec3 encode(vec3 c) { return vec3(encode(c.r), encode(c.g), encode(c.b)); }
vec3 display(vec3 v) {
    vec3 e = uExposure * max(v, 0.0);
    return encode(e * (1.0 + e / (uExposure * uExposure)) / (1.0 + e));
}

vec3 halo(float phi, float z) {
    return texture(uHaloMap, vec2((phi - uSpin) / TAU + 0.5, z / SHADE_H)).rgb
        * table(2, clamp(z, 0.0, SHADE_H - 2.0) / 2.0);
}

vec3 lid(float phi, float r) {
    vec3 s = vec3(0.0);
    for (int x = 0; x < 16; x++)
        s += uLid[x] * exp(${num(LID_SPREAD)} * r / SHADE_R * cos(phi - uSpin - columnAngle(float(x))));
    return mix(s, halo(phi, SHADE_H), smoothstep(SHADE_R - ${num(LID_RIM)}, SHADE_R, r));
}

const int NOTHING = 0, TUBE = 1, LID = 2, TABLE = 3;
vec3 ray(vec2 uv) {
    vec2 s = (uv * 2.0 - 1.0) * uHalf;
    return normalize(uForward + vec3(s.x, 0.0, 0.0) + uUp * s.y);
}
int hit(vec3 d, out vec3 p) {
    p = uEye + d * ((SHADE_H - uEye.y) / d.y);
    if (d.y < 0.0 && dot(p.xz, p.xz) < SHADE_R * SHADE_R) return LID;
    float a = dot(d.xz, d.xz), b = dot(uEye.xz, d.xz), c = dot(uEye.xz, uEye.xz) - SHADE_R * SHADE_R;
    float disc = b * b - a * c;
    if (disc > 0.0) {
        p = uEye + d * ((-b - sqrt(disc)) / a);
        if (p.y >= 0.0 && p.y <= SHADE_H) return TUBE;
    }
    p = uEye + d * ((${num(TABLE_Y)} - uEye.y) / d.y);
    if (uTable && d.y < 0.0 && max(abs(p.x), abs(p.z)) < ${num(TABLE_HALF)}) return TABLE;
    return NOTHING;
}

// A rough grey table under a point light in the middle of the tube: Lambert
// plus the faint GGX sheen three.js gives a roughness of 1.
vec3 tableLight(vec3 p, vec3 d) {
    const vec3 albedo = vec3(${TABLE_COLOR.map(num).join(', ')});
    vec3 l = vec3(0.0, SHADE_H * 0.5, 0.0) - p;
    vec3 irradiance = uGlow * (l.y / length(l)) / dot(l, l);
    l = normalize(l);
    float vh = clamp(dot(-d, normalize(l - d)), 0.0, 1.0);
    float fresnel = exp2((-5.55473 * vh - 6.98316) * vh);
    float sheen = (0.04 * (1.0 - fresnel) + fresnel) * 0.5 / max(l.y - d.y, 1e-6);
    return (irradiance * (albedo + sheen) + ${num(AMBIENT)} * albedo) / PI;
}

vec4 shade(int what, vec3 p, vec3 d) {
    float phi = atan(p.x, p.z);
    vec3 room = uRoom * smoothstep(${num(ROOM_FROM)}, SHADE_H, p.y);
    if (what == TUBE) {
        float u = wrapAngle(phi - atan(uEye.x, uEye.z)) / PI + 0.5;
        vec3 core = texture(uCoreMap, vec2(u, p.y / SHADE_H)).rgb;
        return vec4(display((halo(phi, p.y) + core) * ${num(NORM * 1000)} * 0.001 + room), 1.0);
    }
    if (what == LID) return vec4(display(lid(phi, length(p.xz)) * ${num(NORM * 1000)} * 0.001 + room), 1.0);
    if (what == TABLE) return vec4(encode(tableLight(p, d)), 1.0);
    return uTable ? vec4(${BACKGROUND.map(num).join(', ')}, 1.0) : vec4(0.0);
}

void main() {
    // Four rays a pixel, but only an outline needs them all shaded.
    vec3 p[4];
    vec3 d[4];
    int what[4];
    const vec2 at[4] = vec2[4](vec2(-0.125, -0.375), vec2(0.375, -0.125), vec2(0.125, 0.375), vec2(-0.375, 0.125));
    for (int i = 0; i < 4; i++) {
        d[i] = ray(vUv + at[i] * uPixel);
        what[i] = hit(d[i], p[i]);
    }
    if (what[0] == what[1] && what[1] == what[2] && what[2] == what[3]) {
        vec3 dc = ray(vUv), pc;
        int w = hit(dc, pc);
        outColor = shade(w, pc, dc);
        return;
    }
    vec4 s = vec4(0.0);
    for (int i = 0; i < 4; i++) s += shade(what[i], p[i], d[i]);
    outColor = s * 0.25;
}`;

// One LED apart is four texels of the halo map; a core's spot is 10 mm wide
// against 1.6 mm a texel of the core map. Finer maps do not show.
const HALO_MAP = [64, 48];
const CORE_MAP = [96, 128];

class Gpu {
    constructor() {
        this.canvas = document.createElement('canvas');
        this.lost = false;
        this.canvas.addEventListener('webglcontextlost', (e) => {
            e.preventDefault(); // or it is never given back
            this.lost = true;
        });
        this.canvas.addEventListener('webglcontextrestored', () => {
            this.build();
            this.lost = false;
            for (const lamp of lamps) lamp.redraw();
        });
        const gl = this.gl = this.canvas.getContext('webgl2', {
            alpha: true, premultipliedAlpha: true, antialias: false, depth: false, stencil: false,
        });
        if (!gl) throw new Error('no WebGL2');
        this.lid = new Float32Array(16 * 3);
        this.build();
    }

    build() {
        const gl = this.gl;
        // Half-float targets are what the light needs; either one gives them.
        if (!gl.getExtension('EXT_color_buffer_float') && !gl.getExtension('EXT_color_buffer_half_float'))
            throw new Error('no half-float targets');
        const vertex = this.shader(gl.VERTEX_SHADER, VERTEX);
        this.halo = this.program(vertex, HALO_PASS);
        this.core = this.program(vertex, CORE_PASS);
        this.scene = this.program(vertex, SCENE_PASS);

        this.leds = this.texture(0, 16, 16, gl.RGBA32F, gl.RGBA, gl.FLOAT, null, gl.NEAREST);
        const width = Math.max(LAMP.halo.length, LAMP.core.length, LAMP.shade.length);
        const tables = new Float32Array(width * 3);
        [LAMP.halo, LAMP.core, LAMP.shade].forEach((t, row) => tables.set(t, row * width));
        this.texture(1, width, 3, gl.R32F, gl.RED, gl.FLOAT, tables, gl.NEAREST);
        this.haloTarget = this.target(2, ...HALO_MAP);
        this.coreTarget = this.target(3, ...CORE_MAP);
        gl.bindVertexArray(gl.createVertexArray());
        gl.activeTexture(gl.TEXTURE0);
    }

    shader(type, source) {
        const gl = this.gl, s = gl.createShader(type);
        gl.shaderSource(s, source);
        gl.compileShader(s);
        return s;
    }

    program(vertex, fragmentSource) {
        const gl = this.gl, id = gl.createProgram(), fragment = this.shader(gl.FRAGMENT_SHADER, fragmentSource);
        gl.attachShader(id, vertex);
        gl.attachShader(id, fragment);
        gl.linkProgram(id);
        if (!gl.getProgramParameter(id, gl.LINK_STATUS) && !gl.isContextLost())
            throw new Error(gl.getShaderInfoLog(fragment) || gl.getProgramInfoLog(id));
        const at = {};
        for (let i = gl.getProgramParameter(id, gl.ACTIVE_UNIFORMS) - 1; i >= 0; i--) {
            const {name} = gl.getActiveUniform(id, i);
            at[name] = gl.getUniformLocation(id, name);
        }
        gl.useProgram(id);
        ['uLeds', 'uTables', 'uHaloMap', 'uCoreMap'].forEach((name, unit) => at[name] && gl.uniform1i(at[name], unit));
        return {id, at};
    }

    texture(unit, width, height, internal, format, type, data, filter) {
        const gl = this.gl, id = gl.createTexture();
        gl.activeTexture(gl.TEXTURE0 + unit);
        gl.bindTexture(gl.TEXTURE_2D, id);
        gl.texImage2D(gl.TEXTURE_2D, 0, internal, width, height, 0, format, type, data);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        // Unit 2 is the halo, which goes all the way round.
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, unit === 2 ? gl.REPEAT : gl.CLAMP_TO_EDGE);
        return id;
    }

    target(unit, width, height) {
        const gl = this.gl;
        const texture = this.texture(unit, width, height, gl.RGBA16F, gl.RGBA, gl.HALF_FLOAT, null, gl.LINEAR);
        const id = gl.createFramebuffer();
        gl.bindFramebuffer(gl.FRAMEBUFFER, id);
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0);
        const ok = gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE;
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        if (!ok && !gl.isContextLost()) throw new Error('half-float target refused');
        return {id, width, height};
    }

    /** Draws lamps side by side on the shared canvas and copies each to its own. */
    draw(list) {
        if (this.lost) return;
        const gl = this.gl;
        const limit = Math.min(4096, gl.getParameter(gl.MAX_TEXTURE_SIZE));
        while (list.length) {
            // Rows of tiles, as many lamps as fit one canvas.
            const tiles = [];
            let x = 0, y = 0, row = 0, width = 0;
            for (const lamp of list) {
                const w = Math.min(lamp.canvas.width, limit), h = Math.min(lamp.canvas.height, limit);
                if (x + w > limit) {
                    x = 0;
                    y += row;
                    row = 0;
                }
                if (y + h > limit) break;
                tiles.push({lamp, x, y, w, h});
                x += w;
                row = Math.max(row, h);
                width = Math.max(width, x);
            }
            const height = y + row;
            list = list.slice(tiles.length);
            // Only ever grows: a new size means a new buffer.
            if (this.canvas.width < width) this.canvas.width = width;
            if (this.canvas.height < height) this.canvas.height = height;
            for (const t of tiles) this.drawTile(t);
            for (const {lamp, x, y, w, h} of tiles) {
                lamp.context.globalCompositeOperation = 'copy';
                lamp.context.drawImage(this.canvas, x, this.canvas.height - y - h, w, h, 0, 0, lamp.canvas.width, lamp.canvas.height);
            }
        }
    }

    drawTile({lamp, x, y, w, h}) {
        const gl = this.gl;
        gl.activeTexture(gl.TEXTURE0);
        gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 16, 16, gl.RGBA, gl.FLOAT, lamp.leds);
        const pass = ({id, at}, target, uniforms) => {
            gl.bindFramebuffer(gl.FRAMEBUFFER, target ? target.id : null);
            if (target) gl.viewport(0, 0, target.width, target.height);
            else gl.viewport(x, y, w, h);
            gl.useProgram(id);
            if (at.uSpin) gl.uniform1f(at.uSpin, lamp.spin);
            if (at.uEye) gl.uniform3fv(at.uEye, EYE);
            uniforms?.(at);
            gl.drawArrays(gl.TRIANGLES, 0, 3);
        };
        pass(this.halo, this.haloTarget);
        pass(this.core, this.coreTarget);
        const camera = cameraFor(w, h, lamp.zoom);
        pass(this.scene, null, (at) => {
            gl.uniform3fv(at.uForward, camera.forward);
            gl.uniform3fv(at.uUp, camera.up);
            gl.uniform2fv(at.uHalf, camera.half);
            gl.uniform2f(at.uPixel, 1 / w, 1 / h);
            gl.uniform1f(at.uExposure, lamp.exposure);
            const light = spill(lamp.leds);
            gl.uniform3fv(at.uGlow, light.map((v) => v * LAMP_CANDELA));
            gl.uniform3fv(at.uRoom, light.map((v) => lamp.table ? 0 : v * ROOM_LIGHT));
            gl.uniform1i(at.uTable, lamp.table ? 1 : 0);
            gl.uniform3fv(at['uLid[0]'], lidColumns(lamp.leds, this.lid));
        });
    }
}

// ------------------------------------------------------------------- fallback --
// The same light on a coarse grid over the tube's outline, stretched into it by
// the browser. What each LED adds to each cell depends only on the view, and
// all cards of a page share one.
const FINE = [28, 48];   // 3.6 x 4.2 mm: single LEDs still show
const COARSE = [16, 28]; // for a card, where a cell is a few pixels anyway
const LID_STOPS = 9;     // across the lid, which from here is hardly more than a line
const NEGLIGIBLE = 0.02; // against ~100 for the whole matrix: a lit LED's far tail

const softViews = new Map();

function softView(camera, spin, grid) {
    const key = [...camera.half, spin, grid[0]].map((v) => v.toFixed(3)).join();
    const cached = softViews.get(key);
    if (cached) return cached;

    // World -> picture, 0..1 from the top left.
    const project = (x, y, z) => {
        const v = [x - EYE[0], y - EYE[1], z - EYE[2]];
        const dot = (a) => v[0] * a[0] + v[1] * a[1] + v[2] * a[2];
        const depth = dot(camera.forward);
        return [0.5 + v[0] / depth / camera.half[0] / 2, 0.5 - dot(camera.up) / depth / camera.half[1] / 2];
    };
    const R = LAMP.shadeRadius, H = LAMP.shadeHeight;
    // Where the tube turns away from the eye.
    const edge = Math.acos(R / Math.hypot(EYE[0], EYE[2]));
    const arc = (y, from, to) => Array.from({length: 25}, (_, i) => {
        const a = from + (to - from) * i / 24;
        return project(R * Math.sin(a), y, R * Math.cos(a));
    });
    const front = [...arc(0, -edge, edge), ...arc(H, edge, -edge)];
    const lid = arc(H, 0, TAU);
    const xs = front.map((p) => p[0]), ys = front.map((p) => p[1]);
    const box = [Math.min(...xs), Math.min(...ys), Math.max(...xs), Math.max(...ys)];

    const [gw, gh] = grid;
    const cells = Array.from({length: 256}, () => ({at: [], weight: []}));
    const room = new Float32Array(gw * gh);
    for (let j = 0; j < gh; j++)
        for (let i = 0; i < gw; i++) {
            const u = box[0] + (box[2] - box[0]) * (i + 0.5) / gw, v = box[1] + (box[3] - box[1]) * (j + 0.5) / gh;
            const sx = (u * 2 - 1) * camera.half[0], sy = (1 - v * 2) * camera.half[1];
            let d = camera.forward.map((f, k) => f + camera.up[k] * sy + (k === 0 ? sx : 0));
            const len = Math.hypot(...d);
            d = d.map((c) => c / len);
            const a = d[0] ** 2 + d[2] ** 2, b = EYE[0] * d[0] + EYE[2] * d[2];
            const disc = b * b - a * (EYE[0] ** 2 + EYE[2] ** 2 - R * R);
            // A cell just past the outline takes the light at the outline.
            const t = (-b - Math.sqrt(Math.max(disc, 0))) / a;
            const p = EYE.map((e, k) => e + d[k] * t);
            const phi = Math.atan2(p[0], p[2]), z = Math.min(Math.max(p[1], 0), H);
            room[j * gw + i] = roomShare(z);
            for (let y = 0; y < 16; y++)
                for (let x = 0; x < 16; x++) {
                    const w = haloWeight(phi - spin, z, x, y) + coreWeight(p, d, spin, x, y);
                    if (w < NEGLIGIBLE) continue;
                    cells[y * 16 + x].at.push((j * gw + i) * 3);
                    cells[y * 16 + x].weight.push(w * NORM);
                }
        }
    const leds = cells.map(({at, weight}) => ({at: Uint16Array.from(at), weight: Float32Array.from(weight)}));
    const top = Float32Array.from({length: 256 * LID_STOPS}, (_, k) => {
        const i = Math.floor(k / LID_STOPS), at = (k % LID_STOPS) / (LID_STOPS - 1) * 2 - 1;
        return lidWeight(Math.sign(at) * TAU / 4 - spin, Math.abs(at) * R, i & 15, i >> 4) * NORM;
    });
    const view = {front, lid, box, leds, top, room, foot: project(0, 0, 0)};
    // A lamp being turned makes a view per step; keep the last few.
    if (softViews.size >= 6) softViews.delete(softViews.keys().next().value);
    softViews.set(key, view);
    return view;
}

// display() of every light there is, by its square root: the eye's own steps
// are finest in the dark. 1 is full white; more only saturates.
const SHADES = 2048;
const shadeTables = new Map();

function shadesFor(exposure) {
    let t = shadeTables.get(exposure);
    if (!t) shadeTables.set(exposure, t = Uint8Array.from({length: SHADES + 1}, (_, i) => Math.round(display((i / SHADES) ** 2, exposure))));
    return t;
}

const softCanvases = new Map();

function softCanvas(grid) {
    let soft = softCanvases.get(grid);
    if (!soft) {
        const canvas = document.createElement('canvas');
        [canvas.width, canvas.height] = grid;
        const context = canvas.getContext('2d', {willReadFrequently: true}); // written every frame: keep it in memory
        const image = context.createImageData(...grid);
        image.data.fill(255);
        soft = {canvas, context, image, light: new Float32Array(grid[0] * grid[1] * 3)};
        softCanvases.set(grid, soft);
    }
    return soft;
}

function drawSoft(lamp) {
    const {canvas, context: c, leds, exposure} = lamp;
    const w = canvas.width, h = canvas.height;
    const camera = cameraFor(w, h, lamp.zoom);
    // The tube is 100 mm wide, 634 mm away.
    const grid = 100 / 634 / camera.half[0] / 2 * w > 200 ? FINE : COARSE;
    const view = softView(camera, lamp.spin, grid);
    const soft = softCanvas(grid), softLight = soft.light;
    softLight.fill(0);
    const lid = new Float32Array(LID_STOPS * 3);
    for (let i = 0; i < 256; i++) {
        const r = leds[i * 4], g = leds[i * 4 + 1], b = leds[i * 4 + 2];
        if (r === 0 && g === 0 && b === 0) continue;
        const {at, weight} = view.leds[i];
        for (let k = 0; k < at.length; k++) {
            const o = at[k], f = weight[k];
            softLight[o] += r * f;
            softLight[o + 1] += g * f;
            softLight[o + 2] += b * f;
        }
        for (let k = 0; k < LID_STOPS; k++) {
            const f = view.top[i * LID_STOPS + k];
            lid[k * 3] += r * f;
            lid[k * 3 + 1] += g * f;
            lid[k * 3 + 2] += b * f;
        }
    }
    if (!lamp.table) {
        const light = spill(leds).map((v) => v * ROOM_LIGHT);
        for (let i = 0; i < view.room.length; i++)
            if (view.room[i] > 0) for (let k = 0; k < 3; k++) softLight[i * 3 + k] += light[k] * view.room[i];
        for (let k = 0; k < lid.length; k++) lid[k] += light[k % 3];
    }
    const shades = shadesFor(exposure), out = soft.image.data;
    for (let i = 0, o = 0; o < out.length; i += 3, o += 4)
        for (let k = 0; k < 3; k++) out[o + k] = shades[Math.min(Math.sqrt(Math.max(softLight[i + k], 0)), 1) * SHADES | 0];
    soft.context.putImageData(soft.image, 0, 0);

    c.globalCompositeOperation = 'source-over';
    c.clearRect(0, 0, w, h);
    if (lamp.table) {
        // A pool of light around the foot, as flat as the table looks from here.
        const light = spill(leds);
        const near = light.map((v, k) => encode((Math.max(v, 0) * 2.2 + AMBIENT) * TABLE_COLOR[k] / Math.PI));
        c.fillStyle = `rgb(${BACKGROUND.map((v) => v * 255)})`;
        c.fillRect(0, 0, w, h);
        c.save();
        c.translate(view.foot[0] * w, view.foot[1] * h);
        c.scale(1, 0.36);
        const radius = 0.62 * w * lamp.zoom;
        const glow = c.createRadialGradient(0, 0, 0, 0, 0, radius);
        glow.addColorStop(0, `rgba(${near}, 1)`);
        glow.addColorStop(0.35, `rgba(${near}, 0.7)`);
        glow.addColorStop(1, `rgba(${near}, 0)`);
        c.fillStyle = glow;
        c.fillRect(-radius, -radius, 2 * radius, 2 * radius);
        c.restore();
    }
    const path = (points) => {
        c.beginPath();
        points.forEach(([x, y]) => c.lineTo(x * w, y * h));
        c.closePath();
    };
    c.save();
    path(view.front);
    c.clip();
    c.imageSmoothingEnabled = true;
    c.imageSmoothingQuality = 'high';
    const [x0, y0, x1, y1] = view.box;
    c.drawImage(soft.canvas, x0 * w, y0 * h, (x1 - x0) * w, (y1 - y0) * h);
    c.restore();
    path(view.lid);
    const across = view.lid.map(([x]) => x * w);
    const sheen = c.createLinearGradient(Math.min(...across), 0, Math.max(...across), 0);
    for (let k = 0; k < LID_STOPS; k++)
        sheen.addColorStop(k / (LID_STOPS - 1), `rgb(${[0, 1, 2].map((i) => display(lid[k * 3 + i], exposure))})`);
    c.fillStyle = sheen;
    c.fill();
}

// ---------------------------------------------------------------------- lamps --
const lamps = new Set();
let gpu; // undefined until the first lamp; null when WebGL2 is not to be had
let waiting = null;

function theGpu() {
    if (gpu === undefined) {
        try {
            gpu = new Gpu();
        } catch (e) {
            console.warn('lamp3d: рисую без WebGL:', e.message);
            gpu = null;
        }
    }
    return gpu;
}

// All draw() calls of one turn go to the GPU together: copying from its canvas
// makes it finish what it was given, and once is cheaper than per lamp.
function schedule(lamp) {
    if (waiting) {
        waiting.add(lamp);
        return;
    }
    waiting = new Set([lamp]);
    queueMicrotask(() => {
        const list = [...waiting].filter((l) => lamps.has(l) && l.canvas.width && l.canvas.height);
        waiting = null;
        const hard = list.filter((l) => !l.flat && theGpu());
        if (hard.length) gpu.draw(hard);
        for (const l of list) if (!hard.includes(l)) drawSoft(l);
    });
}

const byCanvas = new WeakMap();
const seen = globalThis.IntersectionObserver && new IntersectionObserver((entries) => {
    for (const e of entries) byCanvas.get(e.target)?.setOnScreen(e.isIntersecting);
}, {rootMargin: '80px'});
const sized = globalThis.ResizeObserver && new ResizeObserver((entries) => {
    for (const e of entries) byCanvas.get(e.target)?.resize();
});
globalThis.document?.addEventListener('visibilitychange', () => {
    if (!document.hidden) for (const lamp of lamps) lamp.catchUp();
});

/**
 * Puts a lamp on a canvas. The canvas gets its size from CSS; its bitmap follows.
 * @param {HTMLCanvasElement} canvas without a context of its own yet
 * @param {object} [opts]
 * @param {'table'|'none'} [opts.scene] on the simulator's table, or alone on a
 *     transparent canvas
 * @param {number} [opts.zoom] 1 is the simulator's view; 1.7 fills the canvas with
 *     the lamp
 * @param {number} [opts.angle] radians, as for rotate()
 * @param {number} [opts.exposure] 6 as in the simulator
 * @param {number} [opts.maxPixelRatio] caps the bitmap on dense screens
 * @param {'auto'|'2d'} [opts.mode] '2d' forces the fallback
 */
export function mountLamp(canvas, {scene = 'table', zoom = 1, angle = 0, exposure = 6,
                                   maxPixelRatio = 2, mode = 'auto'} = {}) {
    let onScreen = !seen;
    let stale = true; // what is on the canvas is not what it should be
    const lamp = {
        canvas,
        context: canvas.getContext('2d'),
        leds: new Float32Array(16 * 16 * 4),
        spin: angle,
        table: scene === 'table',
        flat: mode === '2d',
        zoom,
        exposure,
        redraw() {
            stale = true;
            lamp.catchUp();
        },
        catchUp() {
            if (!stale || !api.visible) return;
            stale = false;
            schedule(lamp);
        },
        setOnScreen(yes) {
            onScreen = yes;
            lamp.catchUp();
        },
        resize() {
            const ratio = Math.min(globalThis.devicePixelRatio || 1, maxPixelRatio);
            const w = Math.round(canvas.clientWidth * ratio), h = Math.round(canvas.clientHeight * ratio);
            if (w === canvas.width && h === canvas.height) return;
            canvas.width = w;
            canvas.height = h;
            lamp.redraw();
        },
    };

    const api = {
        /** Shows a frame: 16*16*3 bytes for the strip, row 0 at the bottom. Off
         *  screen it is only kept, and drawn once the canvas scrolls in. */
        draw(pixels) {
            ledLight(pixels, lamp.leds);
            lamp.redraw();
        },
        /** Turns the lamp to an angle in radians; the front moves to the right. */
        rotate(to) {
            lamp.spin = wrapAngle(to);
            lamp.redraw();
        },
        /** After the canvas changed size; done by itself where the browser can. */
        resize: lamp.resize,
        /** On screen, in a tab that is shown: worth computing a frame for. */
        get visible() {
            return onScreen && !document.hidden;
        },
        /** The frame's mean colour as the eye takes it, [r, g, b] 0..255: for a
         *  glow behind the lamp. */
        get glow() {
            return spill(lamp.leds).map((v) => Math.round(display(v, exposure)));
        },
        dispose() {
            lamps.delete(lamp);
            byCanvas.delete(canvas);
            seen?.unobserve(canvas);
            sized?.unobserve(canvas);
        },
    };
    lamps.add(lamp);
    byCanvas.set(canvas, lamp);
    lamp.resize();
    seen?.observe(canvas);
    sized?.observe(canvas);
    return api;
}
