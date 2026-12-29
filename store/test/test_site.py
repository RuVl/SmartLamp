"""The storefront in a real browser, with a make-believe lamp around it.

  uv run --with pytest --with playwright pytest store/test

The catalogue is the sample of store/dev; the pictures are real and need
`python3 tools/wasm.py build` first. `playwright install chromium` once if there
is no browser; BROWSER_KIND=firefox or webkit for the others.
"""
import glob
import json
import os
import re
import sys
from pathlib import Path

import pytest
from playwright.sync_api import expect, sync_playwright

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'dev'))
import serve  # noqa: E402

SAMPLE = Path(__file__).resolve().parents[1] / 'dev/catalog.sample.json'
EVERY = len(json.loads(SAMPLE.read_text())['effects'])
PHONE = {'width': 360, 'height': 740}


@pytest.fixture(scope='session')
def ports():
    return serve.start(0, sample=True)


@pytest.fixture(scope='session')
def browser():
    kind = os.environ.get('BROWSER_KIND', 'chromium')  # or firefox, webkit
    # Any chromium already here will do, whatever this playwright would rather have.
    shells = sorted(glob.glob(os.path.expanduser('~/.cache/ms-playwright/chromium_headless_shell-*/*/*headless*shell*')))
    with sync_playwright() as p:
        b = getattr(p, kind).launch(executable_path=shells[-1] if shells and kind == 'chromium' else None)
        yield b
        b.close()


class Site:
    """One tab: `page` is what is open, `shop` the storefront in it."""

    def __init__(self, browser, ports, **context):
        self.context = browser.new_context(**{'viewport': PHONE, **context})
        self.page = self.context.new_page()
        self.lamp_port, self.shop_port = ports
        self.errors, self.foreign = [], []
        self.page.on('pageerror', lambda e: self.errors.append(str(e)))
        self.page.on('console', lambda m: m.type == 'error' and self.errors.append(m.text))
        self.page.on('request', lambda r: re.match(r'(http://localhost:|data:|blob:)', r.url) or self.foreign.append(r.url))
        self.shop = self.page

    def look(self, path='/shop/'):
        self.page.goto(f'http://localhost:{self.shop_port}{path}')
        return self

    def lamp(self, scene, **q):
        query = '&'.join(f'{k}={v}' for k, v in {'scene': scene, 'gap': self.shop_port - self.lamp_port, 'bare': 1, **q}.items())
        self.page.goto(f'http://localhost:{self.lamp_port}/?{query}')
        self.shop = self.page.frame_locator('#frame')
        return self

    def heard(self):
        """What the storefront has told the lamp's page, greetings aside."""
        return [m for m in self.page.evaluate('window.heard') if m['type'] != 'hello']

    def card(self, name):
        return self.shop.locator('.lamp', has=self.shop.get_by_text(name, exact=True))

    def lit(self, canvas):
        """Waits for the effect on it. Not wait_for_function: the page's own policy forbids its eval."""
        for _ in range(100):
            if self.page.evaluate(f'!!document.querySelector({canvas!r})?.lamp?.show'):
                return
            self.page.wait_for_timeout(50)
        raise AssertionError(f'{canvas} stays dark')

    def ids(self, *names):
        return self.page.evaluate('''async (names) => (await (await fetch('catalog.json')).json()).effects
            .filter((e) => names.includes(e.name)).map((e) => e.id)''', list(names))


@pytest.fixture
def site(browser, ports):
    s = Site(browser, ports)
    yield s
    assert s.errors == []
    assert s.foreign == [], 'the storefront asks nobody but itself'
    s.context.close()


# --- by a plain link ---------------------------------------------------------

def test_plain_link_only_shows(site):
    site.look()
    expect(site.shop.locator('.lamp')).to_have_count(EVERY)
    expect(site.card('Угли').locator('.tag')).to_have_text(re.compile(r'^\d+\sКБ$'))
    expect(site.card('Огонь').locator('.tag')).to_have_text('встроен')
    expect(site.shop.locator('.pick:visible')).to_have_count(0)
    expect(site.shop.locator('#mine')).to_be_hidden()
    expect(site.shop.locator('#howto')).to_contain_text('«Магазин»')
    site.card('Угли').locator('a').click()
    expect(site.shop.locator('.sheet-do')).to_contain_text('откройте панель своей лампы')
    expect(site.shop.locator('.sheet-do button')).to_have_count(0)


def test_lamp_mark_without_a_lamp_around(site):
    site.look('/shop/?lamp=1')
    expect(site.shop.locator('#howto')).to_be_visible()
    expect(site.shop.locator('#mine')).to_be_hidden()


def test_works_under_any_path(site):
    site.look('/slow/?utm=1')
    expect(site.shop.locator('#wait, .wait')).to_be_visible()
    expect(site.shop.locator('.lamp')).to_have_count(EVERY, timeout=8000)


def test_search_and_filter(site):
    site.look()
    site.shop.locator('#search').fill('костер')
    expect(site.shop.locator('.lamp')).to_have_count(1)
    site.shop.locator('#search').fill('подводная лодка')
    expect(site.shop.locator('#blank')).to_contain_text('По запросу «подводная лодка» ничего нет')
    site.shop.get_by_role('button', name='Показать все эффекты').click()
    expect(site.shop.locator('.lamp')).to_have_count(EVERY)
    site.shop.get_by_role('button', name='Вода', exact=True).click()
    expect(site.shop.locator('.shelf h2')).to_have_text(['Вода'])


def test_deep_link_back_and_escape(site):
    site.look('/shop/#/severnoe-siyanie')
    expect(site.shop.locator('#sheet-title')).to_have_text('Северное сияние')
    site.page.keyboard.press('Escape')
    expect(site.shop.locator('#sheet')).to_be_hidden()
    assert site.page.url.endswith('/shop/')
    # Opened from the shelf: the back button closes it, focus returns to the card.
    site.card('Плющ').locator('a').click()
    expect(site.shop.locator('#sheet-title')).to_have_text('Плющ')
    site.page.go_back()
    expect(site.shop.locator('#sheet')).to_be_hidden()
    expect(site.card('Плющ').locator('a')).to_be_focused()


def test_unknown_deep_link_is_just_the_shop(site):
    site.look('/shop/#/net-takogo')
    expect(site.shop.locator('.lamp')).to_have_count(EVERY)
    expect(site.shop.locator('#sheet')).to_be_hidden()


SPY = '''() => { window.sent = []; const lamps = document.querySelector('#sheet canvas').lamp;
    const show = lamps.show, set = show.set, press = show.press;
    show.set = (k, v) => { sent.push([k, v]); set.call(show, k, v); }; show.press = (k) => { sent.push([k]); press.call(show, k); }; }'''


@pytest.mark.parametrize('slug, act, sent', [
    ('ugli', lambda s: s.get_by_label('Скорость').fill('70'), ['speed', 70]),
    ('ugli', lambda s: s.get_by_role('radio', name='Жаркая').check(force=True), ['mood', 1]),
    ('ugli', lambda s: s.get_by_role('button', name='Подуть').click(), ['blow']),
    ('koster', lambda s: s.get_by_label('Отсвет').click(), ['glow', 0]),
    ('ogon', lambda s: s.get_by_label('Палитра').select_option(label='Медь'), ['palette', 2]),
    ('lavovaya-lampa', lambda s: s.get_by_label('Воск').fill('#00ff80'), ['wax', '#00ff80']),
    ('lavovaya-lampa', lambda s: s.get_by_label('Размер: до').fill('25'), ['size', '15..25']),
    ('lavovaya-lampa', lambda s: s.get_by_label('Размер: от').fill('24'), ['size', '21..21']),
    ('metel', lambda s: s.get_by_label('Ветер').press('ArrowLeft'), ['wind', '40,-20']),
])
def test_knobs_reach_the_preview(site, slug, act, sent):
    site.look(f'/shop/#/{slug}')
    site.lit('#sheet canvas')
    site.page.evaluate(SPY)
    act(site.shop.locator('#sheet'))
    assert site.page.evaluate('sent[0]') == sent


def test_text_is_cut_as_the_lamp_cuts_it(site):
    site.look('/shop/')
    site.shop.locator('#search').fill('бегущая')
    site.shop.locator('.lamp a').first.click()
    field = site.shop.locator('.knob-text input')
    field.fill('я' * 60)
    assert field.input_value() == 'я' * 32


# --- troubles ----------------------------------------------------------------

@pytest.mark.parametrize('mood, title', [('broken', 'Каталог не читается'), ('newer', 'Магазин обновился'),
                                         ('empty', 'На полках пока пусто'), ('offline', 'Каталог не загрузился')])
def test_catalogue_troubles(site, mood, title):
    site.look(f'/{mood}/')
    expect(site.shop.locator('#blank h2')).to_have_text(title)
    expect(site.shop.get_by_role('button', name='Попробовать снова')).to_be_visible()
    expect(site.shop.locator('#hero')).to_be_hidden()
    site.errors = [e for e in site.errors if '503' not in e]


def test_without_the_picture_the_shop_still_works(site):
    site.look('/nopreview/')
    expect(site.shop.locator('.lamp')).to_have_count(EVERY)
    site.card('Угли').locator('a').click()
    expect(site.shop.locator('.sheet-text')).to_contain_text('не запустилась')
    site.errors = [e for e in site.errors if '404' not in e]


def test_catalogue_trouble_leaves_the_lamp_list(site):
    site.lamp('some', shop='broken')
    expect(site.shop.locator('.installed li')).to_have_count(4)
    expect(site.shop.locator('.mem-key')).to_contain_text('Свободно')


# --- with a lamp ---------------------------------------------------------------

def test_memory_and_list(site):
    site.lamp('full')
    expect(site.shop.locator('.mem-key')).to_contain_text('604')
    names = site.shop.locator('.installed .row-name')
    expect(names).to_have_text(['Очень большой эффект', 'Плющ', 'Угли'])
    expect(site.shop.locator('.installed .hint')).to_contain_text('удаляются и его настройки')
    expect(site.card('Лавовая лампа').locator('.tag')).to_contain_text('нет места')


def test_batch_install(site):
    site.lamp('some')
    site.card('Свеча').locator('.pick').click()
    site.card('Лавовая лампа').locator('.pick').click()
    dock = site.shop.locator('#dock')
    expect(dock).to_contain_text('Выбрано: 2')
    dock.get_by_role('button', name='Установить').click()
    expect(dock).to_contain_text('Подтвердите в окне лампы')
    expect(site.card('Угли').locator('.pick')).to_be_hidden()
    site.page.locator('#yes').click()
    expect(dock).to_contain_text('Ставлю «', timeout=8000)
    expect(dock).to_contain_text('перезапускается', timeout=8000)
    expect(dock).to_contain_text('Готово: 2 эффекта на лампе', timeout=8000)
    assert site.heard() == [{'v': 1, 'type': 'install', 'ids': site.page.evaluate('heard.at(-1).ids')}]
    assert sorted(site.heard()[0]['ids']) == sorted(site.ids('Свеча', 'Лавовая лампа'))
    expect(site.card('Свеча').locator('.tag')).to_have_text('установлен')
    expect(site.shop.locator('.installed .more')).to_have_count(0)
    expect(site.shop.locator('.installed li')).to_have_count(6)


@pytest.mark.parametrize('scene, slug, button, message', [
    ('some', 'svecha', 'Установить', {'type': 'install', 'ids': ['Свеча']}),
    ('some', 'ugli', 'Удалить', {'type': 'remove', 'id': 'Угли'}),
    ('updates', 'ugli', 'Обновить', {'type': 'install', 'ids': ['Угли']}),
    ('crashed', 'nochnoy-poezd', 'Включить снова', {'type': 'enable', 'id': 'Ночной поезд'}),
    ('damaged', 'ugli', 'Поставить заново', {'type': 'install', 'ids': ['Угли']}),
    ('full', 'svecha', 'Освободить место и установить', {'type': 'install', 'ids': ['Свеча']}),
])
def test_orders_from_the_sheet(site, scene, slug, button, message):
    site.page.add_init_script(f"if (location.search.includes('lamp=1')) location.hash ||= '#/{slug}'")
    site.lamp(scene)
    site.shop.locator('.sheet-do').get_by_role('button', name=button, exact=True).click()
    expect(site.page.locator('#ask')).to_be_visible()
    want = {k: site.ids(*v) if k == 'ids' else site.ids(v)[0] if k == 'id' else v for k, v in message.items()}
    assert site.heard() == [{'v': 1, **want}]
    # Said no in the lamp's window: nothing changed, and the buttons are back.
    site.page.locator('#no').click()
    expect(site.shop.locator('#dock')).to_contain_text('Ничего не изменилось')
    expect(site.shop.locator('.sheet-do').get_by_role('button', name=button, exact=True)).to_be_enabled()


def test_the_strip_follows_the_sheet(site):
    site.lamp('some', yes=1)
    site.card('Свеча').locator('a').click()
    site.shop.locator('.sheet-do').get_by_role('button', name='Установить').click()
    expect(site.shop.locator('#sheet #dock')).to_contain_text('Ставлю «Свеча»', timeout=8000)
    site.shop.get_by_role('button', name='Закрыть').click()
    expect(site.shop.locator('body > #dock')).to_contain_text('«Свеча» на лампе', timeout=8000)


def test_update_all_and_restore(site):
    site.lamp('updates', yes=1)
    expect(site.shop.locator('.note.new')).to_contain_text('Вышли обновления: 2')
    site.shop.get_by_role('button', name='Обновить всё').click()
    expect(site.shop.locator('#dock')).to_contain_text('Эффекты обновлены', timeout=10000)
    expect(site.shop.locator('.note.new')).to_have_count(0)
    site.shop.get_by_role('button', name='Вернуть прежние эффекты').click()
    expect(site.shop.locator('#dock')).to_contain_text('Прежние эффекты снова на лампе', timeout=20000)
    assert [m['type'] for m in site.heard()] == ['update', 'restore']
    expect(site.shop.get_by_role('button', name='Вернуть прежние эффекты')).to_have_count(0)


@pytest.mark.parametrize('fate, text', [('fail', 'прервалась'), ('refuse', 'Обновите страницу')])
def test_failed_install_says_what_to_do(site, fate, text):
    site.lamp('some', yes=1, fate=fate)
    site.card('Свеча').locator('.pick').click()
    site.shop.locator('#dock').get_by_role('button', name='Установить').click()
    expect(site.shop.locator('#dock.bad')).to_contain_text(text, timeout=8000)
    expect(site.card('Свеча').locator('.pick')).to_be_enabled()


def test_switched_off_foreign_and_developer(site):
    site.lamp('crashed')
    expect(site.shop.locator('.note.bad')).to_contain_text('дважды подряд перезапустилась')
    expect(site.card('Ночной поезд').locator('.tag')).to_have_text('выключен после сбоя')
    site.lamp('skipped')
    expect(site.shop.locator('.notes')).to_contain_text('не загружены до следующего запуска')
    site.lamp('dev')
    expect(site.shop.locator('.notes')).to_contain_text('режим разработчика')
    expect(site.shop.locator('.installed')).to_contain_text('не из магазина')


@pytest.mark.parametrize('scene, tag', [('old', 'нужна новая прошивка'), ('other', 'для другой лампы')])
def test_effects_that_do_not_fit(site, scene, tag):
    site.lamp(scene)
    expect(site.card('Угли').locator('.tag')).to_have_text(tag)
    expect(site.shop.locator('.pick:visible')).to_have_count(0)


def test_silent_lamp(site):
    site.lamp('silent')
    expect(site.shop.locator('#mine')).to_contain_text('Лампа не отвечает', timeout=16000)
    expect(site.shop.locator('.lamp')).to_have_count(EVERY)
    site.shop.get_by_role('button', name='Проверить снова').click()
    expect(site.shop.locator('#mine')).to_contain_text('Спрашиваю лампу')


def test_only_the_first_parent_is_believed(site):
    """Messages from other windows, of other shapes and other origins change nothing."""
    site.lamp('some')
    expect(site.shop.locator('.installed li')).to_have_count(4)
    frame = next(f for f in site.page.frames if 'lamp=1' in f.url)
    # From the page itself, not from its parent.
    frame.evaluate('''() => window.postMessage({v: 1, type: 'state', state: {firmware: 1, free: 1, list: []}}, '*')''')
    # From the parent, but not in shape.
    site.page.evaluate('''() => { tell({type: 'state', state: {list: 'x'}}); tell({v: 2, type: 'state', state: {...lamp, list: []}});
        tell({type: 'open', url: 'http://example.com'}); tell(null); }''')
    # From the parent window after it went to another origin.
    frame.evaluate('''() => window.dispatchEvent(new MessageEvent('message', {source: window.parent, origin: 'http://evil.example',
        data: {v: 1, type: 'state', state: {firmware: 1, free: 1, list: []}}}))''')
    site.page.wait_for_timeout(300)
    expect(site.shop.locator('.installed li')).to_have_count(4)


# --- for everybody ---------------------------------------------------------------

@pytest.mark.parametrize('width', [320, 360, 768, 1440])
def test_nothing_sticks_out(site, width):
    site.page.set_viewport_size({'width': width, 'height': 800})
    for path in ('/shop/', '/shop/#/severnoe-siyanie'):
        site.look(path)
        expect(site.shop.locator('.lamp')).to_have_count(EVERY)
        assert site.page.evaluate('document.documentElement.scrollWidth <= innerWidth')
        # A finger needs 44 pixels.
        small = site.page.evaluate('''() => [...document.querySelectorAll('button, .look, select, .knob input')]
            .filter((b) => b.checkVisibility() && b.type !== 'radio' && b.getAttribute('role') !== 'switch')
            .filter((b) => b.getBoundingClientRect().height < 43.5).map((b) => b.outerHTML.slice(0, 80))''')
        assert small == []


def test_less_motion(browser, ports):
    s = Site(browser, ports, reduced_motion='reduce').look()
    s.lit('#hero-canvas')
    s.page.wait_for_timeout(500)
    frames = "(() => { const c = document.querySelector('#hero-canvas'); return c.toDataURL(); })()"
    first = s.page.evaluate(frames)
    s.page.wait_for_timeout(700)
    assert s.page.evaluate(frames) == first, 'the lamps stand still'
    s.context.close()


def test_pause_stops_every_lamp(site):
    site.look()
    site.lit('#hero-canvas')
    site.shop.get_by_role('button', name='Остановить лампы').click()
    site.page.wait_for_timeout(200)
    shot = "document.querySelector('#hero-canvas').toDataURL()"
    first = site.page.evaluate(shot)
    site.page.wait_for_timeout(500)
    assert site.page.evaluate(shot) == first
    site.shop.get_by_role('button', name='Оживить лампы').click()
    site.page.wait_for_timeout(700)
    assert site.page.evaluate(shot) != first
