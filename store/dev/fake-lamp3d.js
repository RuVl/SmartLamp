// Stands in for lamp3d.js: a frosted tube drawn with plain 2D calls.
export function mountLamp(canvas) {
    const small = document.createElement('canvas');
    small.width = 10;
    small.height = 16;
    const s = small.getContext('2d'), image = s.createImageData(10, 16), g = canvas.getContext('2d');
    let turn = 0;
    const lamp = {
        resize() {
            const r = devicePixelRatio;
            canvas.width = Math.max(1, canvas.clientWidth * r);
            canvas.height = Math.max(1, canvas.clientHeight * r);
        },
        rotate(a) { turn = a; },
        draw(px) {
            for (let y = 0; y < 16; ++y) for (let i = 0; i < 10; ++i) {
                const phi = Math.asin((i + .5 - 5) / 5) - turn;
                const x = ((Math.floor(phi / Math.PI * 8 + 8) % 16) + 16) % 16, o = ((15 - y) * 10 + i) * 4;
                for (let c = 0; c < 3; ++c) image.data[o + c] = 255 * Math.pow(px[(y * 16 + x) * 3 + c] / 255, .5);
                image.data[o + 3] = 255;
            }
            s.putImageData(image, 0, 0);
            const h = canvas.height * .94, w = h * .5, x0 = (canvas.width - w) / 2, y0 = canvas.height - h - 2;
            g.clearRect(0, 0, canvas.width, canvas.height);
            g.imageSmoothingQuality = 'high';
            g.save();
            g.beginPath();
            g.roundRect(x0, y0, w, h, [w * .04, w * .04, w * .02, w * .02]);
            g.clip();
            g.fillStyle = '#150e0e';
            g.fillRect(x0, y0, w, h);
            g.filter = `blur(${w / 26}px)`;
            g.drawImage(small, x0 - w * .02, y0 + h * .05, w * 1.04, h * .9);
            g.filter = 'none';
            const shade = g.createLinearGradient(x0, 0, x0 + w, 0);
            shade.addColorStop(0, '#0007');
            shade.addColorStop(.18, '#0000');
            shade.addColorStop(.82, '#0000');
            shade.addColorStop(1, '#0007');
            g.fillStyle = shade;
            g.fillRect(x0, y0, w, h);
            g.restore();
        },
        dispose() {},
    };
    lamp.resize();
    return lamp;
}
