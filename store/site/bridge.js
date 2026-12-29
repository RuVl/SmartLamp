// The conversation with the lamp's own page, which holds this one in a frame.
//
// This page never talks to the lamp: a browser would not let it, and a page from
// the internet should not be able to. It says what the person wants, by effect id;
// the lamp's page asks them to confirm, fetches the files and does the work.
//
// The lamp's address is whatever the home router gave it, so the origin cannot be
// known beforehand. It is taken from the first valid message of the parent window
// and never changes after that; everything but the first hello goes only there.

import {readLamp} from './catalog.js';

const HELLO_MS = 1500;    // the lamp's page may still be waking up: ask again
const SILENT_MS = 12000;  // then say that the lamp does not answer

const sender = (e) => {
    try {
        return new URL(e.origin).protocol === 'http:';
    } catch {
        return false; // 'null': a file or a sandbox, not a lamp
    }
};

export function connect({onState, onProgress, onResult, onSilent}, win = window) {
    if (win.parent === win) return null;
    let origin = null, answered = false, timer = 0, asked = 0;

    const post = (message) => win.parent.postMessage({v: 1, ...message}, origin ?? '*');

    function hello() {
        clearInterval(timer);
        answered = false;
        asked = Date.now();
        post({type: 'hello'});
        timer = setInterval(() => {
            if (answered) return clearInterval(timer);
            if (Date.now() - asked > SILENT_MS) {
                clearInterval(timer);
                onSilent();
            } else post({type: 'hello'});
        }, HELLO_MS);
    }

    win.addEventListener('message', (e) => {
        if (e.source !== win.parent || (origin !== null && e.origin !== origin) || !sender(e)) return;
        const m = e.data;
        if (!m || typeof m !== 'object' || m.v !== 1) return;
        const lamp = m.type === 'state' ? readLamp(m.state) : null;
        if (!lamp && m.type !== 'progress' && m.type !== 'result') return;
        origin = e.origin;
        answered = true;
        if (lamp) onState(lamp);
        else if (m.type === 'progress') onProgress({id: m.id, done: Number(m.done) || 0, total: Number(m.total) || 0});
        else onResult({ok: m.ok === true, cancelled: m.cancelled === true, error: typeof m.error === 'string' ? m.error.slice(0, 300) : ''});
    });

    const command = (type) => (extra) => origin !== null && post({type, ...extra});
    hello();
    return {
        hello,
        install: (ids) => command('install')({ids}),
        remove: (id) => command('remove')({id}),
        enable: (id) => command('enable')({id}),
        update: command('update'),
        restore: command('restore'),
    };
}
