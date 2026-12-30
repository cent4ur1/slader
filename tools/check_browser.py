#!/usr/bin/env python3
"""Exercise the embedded demo and loopback map selection in Chromium."""
import argparse
import base64
from contextlib import contextmanager
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import secrets
import signal
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from urllib.error import HTTPError, URLError
from urllib.parse import urlsplit
from urllib.request import Request, urlopen


def available_port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


@contextmanager
def process(command, env=None):
    child = subprocess.Popen(command, stdout=subprocess.DEVNULL, env=env)
    try:
        yield child
    finally:
        if child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()


def http(url, body=None, method=None, headers=None):
    data = None if body is None else json.dumps(body).encode()
    request = Request(url, data, {"Content-Type": "application/json", **(headers or {})}, method=method)
    with urlopen(request, timeout=5) as response:
        return json.load(response)


def until(label, check, timeout=12):
    deadline = time.monotonic() + timeout
    error = None
    while time.monotonic() < deadline:
        try:
            if check():
                return
        except URLError as exc:
            error = exc
        time.sleep(0.1)
    raise AssertionError(label) from error


class Browser:
    def __init__(self, driver, chromium, no_sandbox):
        flags = ["--headless", "--disable-dev-shm-usage", "--window-size=1440,900"]
        if no_sandbox:
            flags.append("--no-sandbox")
        response = http(driver + "/session", {"capabilities": {"alwaysMatch": {
            "browserName": "chrome", "goog:chromeOptions": {"binary": chromium, "args": flags},
        }}})
        self.url = driver + "/session/" + response["value"]["sessionId"]

    def call(self, route, body=None, method=None):
        return http(self.url + route, body, method)["value"]

    def script(self, code):
        return self.call("/execute/sync", {"script": code, "args": []})

    def click(self, selector):
        element = self.call("/element", {"using": "css selector", "value": selector})
        self.call("/element/" + element["element-6066-11e4-a52e-4f735466cecf"] + "/click", {})

    def screenshot(self, directory, filename):
        if directory:
            self.call("/execute/async", {"args": [], "script": """
                const done = arguments[0];
                Promise.allSettled(document.getAnimations().map((animation) => animation.finished)).then(done);
            """})
            directory.mkdir(parents=True, exist_ok=True)
            (directory / filename).write_bytes(base64.b64decode(self.call("/screenshot")))


def check_custom_image(browser):
    assert browser.call("/execute/async", {"script": """
        const done = arguments[arguments.length - 1];
        fetch('/api/map?map=de_synthetic')
          .then(response => response.json())
          .then(async (map) => {
            const image = new Image();
            image.src = '/api/map/image?map=' + encodeURIComponent(map.name);
            await image.decode();
            const canvas = document.createElement('canvas');
            canvas.width = image.naturalWidth;
            canvas.height = image.naturalHeight;
            const context = canvas.getContext('2d');
            context.drawImage(image, 0, 0);
            done(canvas.width === 1 && canvas.height === 1 &&
                 context.getImageData(0, 0, 1, 1).data[3] === 255);
          }).catch(() => done(false));
    """, "args": []})


def check_markers(browser):
    browser.script("""
        const ctx = document.querySelector('#radar').getContext('2d');
        for (const [method, record] of Object.entries({
          clearRect: () => { window.radarPaint = { text: [], fills: [] }; },
          fillText: (text) => window.radarPaint?.text.push(text),
          fill: () => window.radarPaint?.fills.push(ctx.fillStyle),
        })) {
          const original = ctx[method];
          ctx[method] = function (...args) { original.apply(this, args); record(...args); };
        }
    """)
    until("each grenade type and the smoke footprint are painted", lambda: browser.script("""
        return window.radarPaint?.fills.includes('rgba(160, 166, 173, 0.4)') &&
          ['S', 'F', 'HE', 'M', 'I', 'D', 'FIRE', 'C4'].every(text => radarPaint.text.includes(text));
    """))
    until("dropped equipment names are painted", lambda: browser.script(
        "return window.radarPaint?.text.includes('Defuse Kit')"))
    browser.click("#toggle-settings")
    browser.click("#show-grenades")
    until("grenades toggle leaves dropped equipment", lambda: browser.script("""
        return window.radarPaint?.text.includes('Defuse Kit') &&
          !radarPaint.fills.includes('rgba(160, 166, 173, 0.4)') && !radarPaint.text.includes('FIRE');
    """))
    browser.click("#show-grenades")
    browser.click("#show-equipment")
    until("equipment toggle leaves grenades", lambda: browser.script(
        "return window.radarPaint?.text.includes('FIRE') && !radarPaint.text.includes('Defuse Kit')"))
    browser.click("#show-equipment")
    browser.script("""
        const input = document.querySelector('#color-team');
        input.value = '#1264ab';
        input.dispatchEvent(new Event('input'));
    """)
    until("custom teammate color is painted", lambda: browser.script(
        "return window.radarPaint?.fills.includes('#1264ab')"))
    browser.click("#competitive-colors")
    until("assigned teammate color is painted", lambda: browser.script(
        "return window.radarPaint?.fills.includes('#7ad85e') && !radarPaint.fills.includes('#1264ab')"))
    browser.click("#toggle-settings")
    browser.call("/refresh", {})
    assert browser.script("return document.querySelector('#competitive-colors').checked && "
                          "document.querySelector('#color-team').value === '#1264ab'")
    browser.click("#toggle-roster")
    until("assigned color reaches roster", lambda: browser.script(
        "return document.querySelector('[data-player-id=\"2\"] .team-marker')?.style.backgroundColor "
        "=== 'rgb(122, 216, 94)'"))
    browser.click("#toggle-settings")
    browser.click("#competitive-colors")
    browser.click("#toggle-roster")
    until("custom color reaches roster when reopened", lambda: browser.script(
        "return document.querySelector('[data-player-id=\"2\"] .team-marker')?.style.backgroundColor "
        "=== 'rgb(18, 100, 171)'"))
    browser.click("#toggle-settings")
    browser.click("#reset-settings")
    assert browser.script("return document.querySelector('#color-team').value === '#61c7e8'")
    browser.click("#close-panel")


def check_pinch(browser):
    browser.script("""
        const ctx = document.querySelector('#radar').getContext('2d');
        const draw = ctx.drawImage;
        window.radarTransforms = [];
        ctx.drawImage = function (...args) {
          const {a, e, f} = this.getTransform();
          const last = radarTransforms.at(-1);
          if (!last || a !== last[0] || e !== last[1] || f !== last[2]) radarTransforms.push([a, e, f]);
          draw.apply(this, args);
        };
    """)
    until("map transform is available", lambda: browser.script("return radarTransforms.length > 0"))
    width, height, dpr = browser.script("return [innerWidth, innerHeight, Math.min(2, devicePixelRatio)]")
    x, y = width // 2 + 20, height // 2 - 40

    def move(px, py):
        return {"type": "pointerMove", "x": px, "y": py}

    down = {"type": "pointerDown", "button": 0}
    up = {"type": "pointerUp", "button": 0}
    pause = {"type": "pause", "duration": 100}
    fingers = [
        [move(x - 40, y), down, move(x - 30, y), pause, pause, move(x - 40, y),
         move(x - 75, y + 12), pause, move(x - 65, y + 12), pause,
         move(x - 50, y), pause, pause, move(x - 22, y), up, pause],
        [move(x + 40, y), down, pause, move(x + 50, y), pause, move(x + 40, y),
         move(x + 85, y + 12), pause, move(x + 95, y + 12), pause,
         move(x + 50, y), pause, up],
    ]
    browser.call("/actions", {"actions": [
        {"type": "pointer", "id": f"finger-{i}", "parameters": {"pointerType": "touch"}, "actions": actions}
        for i, actions in enumerate(fingers)
    ]})
    transforms = browser.script("return radarTransforms")
    scale, left, top = transforms[0]

    def painted(zoom, pan_x, pan_y):
        expected = [zoom * scale, zoom * (left - x * dpr) + (x + pan_x) * dpr,
                    zoom * (top - y * dpr) + (y + pan_y) * dpr]
        return any(all(abs(actual - target) < 0.1 for actual, target in zip(transform, expected))
                   for transform in transforms)

    assert painted(1, 10, 0), "staggered finger movements pan at minimum zoom"
    assert painted(2, 5, 12), "pinch zooms and pans around the moving midpoint"
    assert painted(2, 15, 12), "two fingers pan without changing zoom"
    assert painted(1.25, 0, 0), "pinching inward zooms out"
    assert painted(1.25, 28, 0), "remaining finger keeps panning after pinch"
    assert browser.script("""
        const {settings} = JSON.parse(localStorage.getItem('sladar.settings.v1'));
        return Math.abs(settings.zoom - 1.25) < 0.001 && document.querySelector('#roster-panel').hidden;
    """)
    browser.click("#zoom-fit")


def check_motion(browser, radar):
    cdp = "/goog/cdp/execute"
    script = browser.call(cdp, {"cmd": "Page.addScriptToEvaluateOnNewDocument", "params": {"source": """
        window.EventSource = class extends EventTarget {
          constructor() {
            super();
            window.testStream = this;
            setTimeout(() => this.onopen(), 0);
          }
          close() {}
        };
    """}})
    try:
        browser.call("/url", {"url": radar})
    finally:
        browser.call(cdp, {"cmd": "Page.removeScriptToEvaluateOnNewDocument", "params": script})

    result = browser.call("/execute/async", {"args": [], "script": """
        const done = arguments[0];
        (async () => {
          const snapshot = await (await fetch('/api/snapshot')).json();
          const local = snapshot.players.find((player) => player.local);
          const ctx = document.querySelector('#radar').getContext('2d');
          let markerX;
          const arc = ctx.arc;
          ctx.arc = function (x, y, radius, ...rest) {
            if (radius === 3.5) markerX = x;
            arc.call(this, x, y, radius, ...rest);
          };
          function publish(offset) {
            testStream.dispatchEvent(new MessageEvent('radar', {data: JSON.stringify({
              ...snapshot, sequence: ++snapshot.sequence, items: [],
              players: [{...local, position: {...local.position, x: local.position.x + offset}}]
            })}));
          }
          const mapPainted = new Promise((resolve) => {
            const draw = ctx.drawImage;
            ctx.drawImage = function (...args) {
              draw.apply(this, args);
              ctx.drawImage = draw;
              resolve();
            };
          });
          publish(0);
          await mapPainted;
          const first = markerX;
          const origin = performance.now();
          let now = origin;
          let pendingFrame;
          performance.now = () => now;
          window.requestAnimationFrame = (callback) => { pendingFrame = callback; };
          function paint(offset) {
            now = origin + offset;
            pendingFrame(now);
            return markerX;
          }
          now = origin + 50;
          publish(80);
          const beforeBurst = paint(67);
          now = origin + 135;
          publish(160);
          publish(240);
          const afterBurst = paint(135);
          const middle = paint(155);
          const settled = paint(300);
          const reduce = document.querySelector('#reduce-motion');
          reduce.checked = true;
          reduce.dispatchEvent(new Event('change'));
          publish(320);
          const reduced = paint(300);
          reduce.checked = false;
          reduce.dispatchEvent(new Event('change'));
          done({first, beforeBurst, afterBurst, middle, settled, reduced});
        })().catch((error) => done({error: String(error)}));
    """})
    assert "error" not in result, result
    assert abs(result["beforeBurst"] - result["afterBurst"]) < 0.01, result
    assert result["first"] < result["beforeBurst"] < result["middle"] < result["settled"], result
    assert abs(result["reduced"] - result["settled"] - (result["settled"] - result["first"]) / 3) < 0.01, result


def check_ui(browser, radar, screenshots):
    browser.call("/url", {"url": radar})
    until("demo badge and player count", lambda: browser.script(
        "return document.querySelector('#status-text').textContent === 'Demo' "
        "&& document.querySelector('#player-count').textContent === '8'"))
    until("calibrated Mirage rendered", lambda: browser.script(
        "const c=document.querySelector('#radar'); const pixels=c.getContext('2d').getImageData("
        "0,0,c.width,c.height).data; return pixels.filter((n,i)=>i%4===3 && n>0).length > 10000"))
    assert browser.script(
        "const {left,top,width,height}=document.querySelector('#radar').getBoundingClientRect(); "
        "return left===0 && top===0 && width===innerWidth && height===innerHeight")
    check_custom_image(browser)
    check_markers(browser)
    browser.screenshot(screenshots, "desktop-map.png")
    browser.click("#toggle-roster")
    until("roster opens", lambda: browser.script("return document.querySelectorAll('#roster button').length === 8"))
    assert browser.script(
        "return [...document.querySelectorAll('#roster .roster-weapon')]"
        ".every(el => /(?:Local|Teammate|Enemy) · (?:T|CT) · /.test(el.textContent))")
    # Snapshot updates replace roster rows. Resolve and click the current row in one browser task.
    browser.script("document.querySelector('#roster button').click()")
    assert browser.script("return !document.querySelector('#inspector').hidden")
    browser.screenshot(screenshots, "desktop.png")
    browser.click("#close-panel")
    assert browser.script("return document.querySelector('#roster-panel').hidden")
    browser.click("#toggle-settings")
    layers = browser.script(
        "return [...document.querySelectorAll('#settings fieldset:first-child input')].map(el => [el.id, el.checked])")
    assert {control for control, _ in layers} == {
        "show-enemies", "show-teammates", "show-cones", "show-names", "show-health", "show-armor",
        "show-weapons", "show-spotted", "show-grenades", "show-equipment", "show-bomb",
    }
    for control, previous in layers:
        browser.click("#" + control)
        assert browser.script(f"return document.getElementById('{control}').checked") != previous
    browser.call("/refresh", {})
    for control, previous in layers:
        assert browser.script(f"return document.getElementById('{control}').checked") != previous
    canvas = browser.call("/element", {"using": "css selector", "value": "#radar"})
    key_target = "/element/" + canvas["element-6066-11e4-a52e-4f735466cecf"] + "/value"
    browser.call(key_target, {"text": "+"})
    assert browser.script("return document.querySelector('#zoom-range').valueAsNumber") == 1.1
    browser.call(key_target, {"text": "\ue014"})
    browser.call(key_target, {"text": "r"})
    assert browser.script("return document.querySelector('#rotate-map').checked")
    browser.call(key_target, {"text": "0"})
    assert browser.script("return document.querySelector('#zoom-range').valueAsNumber === 1 "
                          "&& !document.querySelector('#rotate-map').checked")
    if screenshots:
        if not browser.script("return !document.querySelector('#settings').hidden"):
            browser.click("#toggle-settings")
        for control, _ in layers:
            browser.click("#" + control)
        browser.click("#toggle-settings")
    browser.call("/window/rect", {"width": 390, "height": 844})
    assert browser.script("return innerWidth < 500 && document.documentElement.scrollWidth === innerWidth")
    settings = browser.call("/element", {"using": "css selector", "value": "#toggle-settings"})
    settings_key = "/element/" + settings["element-6066-11e4-a52e-4f735466cecf"] + "/value"
    browser.call(settings_key, {"text": "\ue007"})
    assert browser.script("""
        return document.activeElement.id === 'close-panel' &&
          document.querySelector('#toggle-settings').getAttribute('aria-expanded') === 'true';
    """)
    assert browser.script("""
        const panel = document.querySelector('.settings-panel');
        const bounds = panel.getBoundingClientRect();
        return bounds.left >= 0 && bounds.right <= innerWidth && panel.scrollWidth === panel.clientWidth;
    """)
    browser.click("#toggle-roster")
    assert browser.script("""
        const panel = document.querySelector('#side-panel').getBoundingClientRect();
        return panel.left > 0 && panel.right < innerWidth && panel.bottom < innerHeight &&
          document.querySelector('#settings').hidden &&
          document.querySelector('#toggle-settings').getAttribute('aria-expanded') === 'false' &&
          document.querySelector('#toggle-roster').getAttribute('aria-expanded') === 'true';
    """)
    browser.screenshot(screenshots, "mobile.png")
    roster = browser.call("/element", {"using": "css selector", "value": "#toggle-roster"})
    roster_key = "/element/" + roster["element-6066-11e4-a52e-4f735466cecf"] + "/value"
    browser.call(roster_key, {"text": "\ue00c"})
    assert browser.script("""
        return document.querySelector('#side-panel').hidden && document.activeElement.id === 'toggle-roster';
    """)
    check_pinch(browser)
    browser.screenshot(screenshots, "mobile-map.png")


def check_boxes(browser, radar):
    browser.call("/window/rect", {"width": 1440, "height": 900})
    browser.call("/url", {"url": radar})
    until("demo boxes view can start", lambda: browser.script(
        "return document.querySelector('#status-text').textContent === 'Demo'"))
    browser.script("""
        const ctx = document.querySelector('#radar').getContext('2d');
        window.boxPaint = { images: 0, strokes: [], texts: [], rects: 0 };
        for (const [method, record] of Object.entries({
          drawImage: () => { window.boxPaint.images++; },
          strokeRect: (x, y, w, h) => window.boxPaint.strokes.push([x, y, w, h, ctx.strokeStyle]),
          fillRect: () => { window.boxPaint.rects++; },
          fillText: (text) => window.boxPaint.texts.push(text),
        })) {
          const original = ctx[method];
          ctx[method] = function (...args) { original.apply(this, args); record(...args); };
        }
    """)
    browser.click("#toggle-settings")
    browser.click("#show-boxes")
    until("enemy boxes are painted", lambda: browser.script("""
        return window.boxPaint.strokes.some((s) => s[4] === '#ef7379' && s[2] > 2 && s[3] > 2);
    """), timeout=20)
    state = browser.script("""
        return {
          images: window.boxPaint.images,
          mapControlsHidden: document.querySelector('#map-controls').hidden,
          mapSelectDisabled: document.querySelector('#map-select').disabled,
          fovDisabled: document.querySelector('#box-fov').disabled,
          emptyHidden: document.querySelector('#empty-state').hidden,
          title: document.querySelector('#map-name').textContent,
          names: window.boxPaint.texts.some((text) => text.includes('Demo ') && text.includes(' m')),
          healthBars: window.boxPaint.rects
        };
    """)
    assert state["images"] == 0, "map artwork must not be drawn in box view"
    assert state["mapControlsHidden"] and state["mapSelectDisabled"] and not state["fovDisabled"]
    assert state["emptyHidden"] and state["title"] == "Enemy boxes"
    assert state["names"] and state["healthBars"] > 0
    browser.script("""
        const input = document.querySelector('#box-fov');
        input.value = '75';
        input.dispatchEvent(new Event('input'));
    """)
    until("narrower FOV is persisted", lambda: browser.script(
        "return JSON.parse(localStorage.getItem('sladar.settings.v1')).settings.boxFov === 75"))
    browser.click("#show-boxes")
    until("map view returns when boxes are off", lambda: browser.script(
        "return window.boxPaint.images > 0 && !document.querySelector('#map-controls').hidden && "
        "document.querySelector('#map-name').textContent === 'Mirage'"))
    browser.call("/refresh", {})
    assert browser.script("""
        const {settings} = JSON.parse(localStorage.getItem('sladar.settings.v1'));
        return !document.querySelector('#show-boxes').checked && settings.boxFov === 75 &&
          !document.querySelector('#map-controls').hidden;
    """)
    browser.click("#reset-settings")
    browser.click("#close-panel")


def text_is(browser, selector, text):
    return browser.script(f"return document.querySelector({json.dumps(selector)}).textContent === {json.dumps(text)}")


def check_auto_map(browser, radar, token):
    browser.call("/url", {"url": radar})
    def post_map(name=None):
        payload = {"auth": {"token": token}, "provider": {"name": "Counter-Strike 2"}}
        if name:
            payload["map"] = {"name": name, "mode": "competitive", "phase": "live"}
        request = Request(radar + "/api/gsi", json.dumps(payload).encode(), {"Content-Type": "application/json"})
        with urlopen(request, timeout=5) as response:
            assert response.status == 200

    def select(key):
        browser.script(f"""
          const picker = document.querySelector('#map-select');
          picker.value = {json.dumps(key)};
          picker.dispatchEvent(new Event('change'));
        """)

    def rendered_map(name):
        return text_is(browser, "#map-name", name) and browser.script("""
          const canvas = document.querySelector('#radar');
          const pixel = canvas.getContext('2d').getImageData(
            Math.floor(canvas.width / 2), Math.floor(canvas.height / 2), 1, 1).data;
          return pixel[3] > 0 && document.querySelector('#empty-state').hidden;
        """)

    until("waiting for GSI", lambda: text_is(
        browser, "#empty-detail", "Waiting for a CS2 map report. Check the GSI config and token."))
    post_map("de_dust2")
    until("Auto renders Dust II", lambda: rendered_map("Dust II"))
    until("Auto option names the detected map", lambda: text_is(browser, "#map-select option", "Auto · Dust II"))
    select("de_mirage")
    until("manual Mirage renders", lambda: rendered_map("Mirage"))
    post_map("de_nuke")
    until("detected map updates during override", lambda: text_is(browser, "#map-select option", "Auto · Nuke"))
    assert rendered_map("Mirage")
    browser.call("/refresh", {})
    until("manual override persists", lambda: rendered_map("Mirage") and text_is(browser, "#map-select option", "Auto · Nuke"))
    select("de_synthetic")
    until("manual custom map renders", lambda: rendered_map("de_synthetic"))
    select("")
    until("return to Auto renders Nuke", lambda: rendered_map("Nuke"))
    post_map("workshop/123/de_unsupported")
    until("unsupported map is diagnosed", lambda: text_is(browser, "#empty-title", "Map unavailable")
          and text_is(browser, "#map-name", "de_unsupported"))
    post_map()
    until("menu report clears map", lambda: text_is(browser, "#empty-detail", "CS2 has no active map.")
          and text_is(browser, "#map-name", "Radar"))
    post_map("de_dust2")
    until("next map renders after menu", lambda: rendered_map("Dust II"))
    until("expired report clears map", lambda: text_is(browser, "#empty-detail", "CS2 map reports stopped.")
          and text_is(browser, "#map-name", "Radar"), timeout=18)


def check_network(browser, radar):
    browser.call("/url", {"url": radar})
    until("local demo connects", lambda: text_is(browser, "#status-text", "Demo"))

    def ready(enabled):
        return browser.script(
            "const toggle = document.querySelector('#network-enabled'); "
            f"return !toggle.disabled && toggle.checked === {json.dumps(enabled)};")

    def info():
        return browser.script("""
            return {url: document.querySelector('#network-addresses a')?.href,
                    password: document.querySelector('#network-key').textContent};
        """)

    def network_connection(url):
        addr = urlsplit(url)
        return HTTPConnection(addr.hostname, addr.port, timeout=4)

    def basic(password):
        return "Basic " + base64.b64encode(f"sladar:{password}".encode()).decode()

    def remote_status(url, path, headers=None, method="GET"):
        connection = network_connection(url)
        try:
            connection.request(method, path, headers=headers or {})
            return connection.getresponse().status
        finally:
            connection.close()

    def assert_unavailable(url):
        connection = network_connection(url)
        try:
            connection.connect()
            raise AssertionError("Network port still accepts connections")
        except ConnectionRefusedError:
            pass
        finally:
            connection.close()

    browser.click("#toggle-hosting")
    until("sharing is initially off", lambda: ready(False))
    browser.click("#network-enabled")
    until("generated credentials and reachable addresses appear", lambda: ready(True) and info().get("url"))
    shared = info()
    url = shared["url"]
    assert urlsplit(url).port == urlsplit(radar).port
    assert len(shared["password"]) == 32
    credentials = {"Authorization": basic(shared["password"])}
    for path in ("/", "/app.js", "/styles.css", "/api/health", "/api/snapshot", "/api/stream",
                 "/api/maps", "/api/map?map=de_nuke", "/api/map/image?map=de_nuke"):
        assert remote_status(url, path) == 401
        assert remote_status(url, path, {"Authorization": "Basic invalid"}) == 401
    assert remote_status(url, "/", credentials) == 200
    for method in ("GET", "POST"):
        assert remote_status(url, "/api/lan", {**credentials, "X-Sladar-Settings": "1"}, method=method) == 403
    assert remote_status(url, "/api/gsi", credentials, method="POST") == 403

    browser.call("/goog/cdp/execute", {"cmd": "Network.enable", "params": {}})
    browser.call("/goog/cdp/execute", {"cmd": "Network.setExtraHTTPHeaders", "params": {"headers": credentials}})
    try:
        browser.call("/url", {"url": url})
        until("network viewer receives demo snapshots in Chromium", lambda: text_is(browser, "#status-text", "Demo"))
        assert browser.script("return document.querySelector('#network-settings').hidden")
    finally:
        browser.call("/goog/cdp/execute", {"cmd": "Network.setExtraHTTPHeaders", "params": {"headers": {}}})
    browser.call("/url", {"url": radar})
    browser.call("/refresh", {})
    browser.click("#toggle-hosting")
    until("enabled sharing survives page reload", lambda: ready(True) and info() == shared)
    stream = network_connection(url)
    try:
        stream.request("GET", "/api/stream", headers=credentials)
        response = stream.getresponse()
        assert response.status == 200
        assert response.headers["Content-Type"].startswith("text/event-stream")
        while (line := response.readline()) and line != b"event: radar\n":
            pass
        assert line == b"event: radar\n"
        browser.click("#network-enabled")
        until("sharing is disabled", lambda: ready(False))
        response.read()
        assert response.isclosed()
        assert_unavailable(url)
        assert text_is(browser, "#status-text", "Demo")
    finally:
        stream.close()

    browser.call("/window/rect", {"width": 390, "height": 844})
    addr = urlsplit(url)
    with socket.socket() as occupied:
        occupied.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        occupied.bind((addr.hostname, addr.port))
        occupied.listen()
        browser.click("#network-enabled")
        until("bind failure leaves sharing off", lambda: ready(False) and browser.script(
            "return document.querySelector('#network-status').textContent.includes('Could not listen on');"))

    custom = secrets.token_hex(12)
    field = browser.call("/element", {"using": "css selector", "value": "#network-password"})
    browser.call("/element/" + field["element-6066-11e4-a52e-4f735466cecf"] + "/value", {"text": custom})
    browser.click("#network-enabled")
    until("custom password works at narrow width", lambda: ready(True) and info().get("url"))
    assert info() == {"url": url, "password": ""}
    assert remote_status(url, "/api/snapshot", credentials) == 401
    assert remote_status(url, "/api/snapshot", {"Authorization": basic(custom)}) == 200
    assert browser.script("""
        const panel = document.querySelector('#hosting');
        return panel.scrollWidth === panel.clientWidth;
    """)
    browser.click("#network-enabled")
    until("custom sharing is disabled", lambda: ready(False))
    assert_unavailable(url)
    browser.call("/window/rect", {"width": 1440, "height": 900})


def check_funnel(browser, radar, command, scratch, screenshots):
    cli = scratch / "tailscale"
    mode = scratch / "mode"
    target_file = scratch / "target"
    env = {**os.environ, "PATH": str(scratch)}
    with process(command, env=env):
        until("demo starts for Funnel tests", lambda: http(radar + "/api/health"))
        browser.call("/url", {"url": radar})
        browser.click("#toggle-hosting")
        until("missing Tailscale is explained", lambda: text_is(
            browser, "#funnel-status", "Tailscale was not found. Install it and start tailscaled."))
        assert browser.script("return document.querySelector('#funnel-enabled').disabled")

        cli.write_text(f"#!{sys.executable}\n" + r"""
import json
import os
from pathlib import Path
import signal
import sys

directory = Path(__file__).parent
mode = (directory / "mode").read_text()
if sys.argv[1:] == ["status", "--json", "--peers=false"]:
    caps = {} if mode == "https" else {"https": []}
    if mode != "policy":
        caps["funnel"] = []
    print(json.dumps({"BackendState": "NeedsLogin" if mode == "login" else "Running",
                      "Self": {"CapMap": caps}}))
elif sys.argv[1:] == ["serve", "status", "--json"]:
    print('{"Foreground":{"existing":{"TCP":{"443":{"HTTPS":true}}}}}' if mode == "occupied" else 'null')
elif sys.argv[1:3] == ["funnel", "--bg=false"]:
    if mode == "operator":
        sys.exit("Access denied. Configure --operator")
    assert mode == "running"
    (directory / "target").write_text(f"{sys.argv[3]} {os.getpid()}")
    print("Available on the internet:\n\nhttps://radar.example.ts.net/\n", flush=True)
    signal.pause()
else:
    sys.exit(2)
""")
        cli.chmod(0o700)
        for scenario, diagnostic in (
            ("login", "sign in on this computer"),
            ("https", "Enable HTTPS certificates"),
            ("policy", "Enable Funnel for this device"),
            ("occupied", "already uses HTTPS port 443"),
            ("operator", "Set the Tailscale operator"),
        ):
            mode.write_text(scenario)
            until("Funnel button is available on installation", lambda: browser.script(
                "return !document.querySelector('#funnel-enabled').disabled"))
            browser.click("#funnel-enabled")
            until(diagnostic, lambda: diagnostic in browser.script(
                "return document.querySelector('#funnel-status').textContent"))
            assert not target_file.exists()

        mode.write_text("running")
        browser.call("/window/rect", {"width": 390, "height": 844})
        browser.click("#funnel-enabled")
        until("public URL appears", lambda: text_is(browser, "#funnel-addresses a", "https://radar.example.ts.net"))
        url, child_pid = target_file.read_text().split()
        addr = urlsplit(url)
        password = browser.script("return document.querySelector('#funnel-key').textContent")
        assert len(password) == 32
        credentials = {"Authorization": "Basic " + base64.b64encode(f"sladar:{password}".encode()).decode()}
        assert browser.script("""
            const panel = document.querySelector('#hosting');
            return panel.scrollWidth === panel.clientWidth && document.querySelector('#settings').hidden;
        """)
        browser.screenshot(screenshots, "hosting-narrow.png")

        def viewer_status(path, headers=None, method="GET", host="radar.example.ts.net"):
            with_http = HTTPConnection(addr.hostname, addr.port, timeout=3)
            try:
                with_http.request(method, path, headers={"Host": host, **(headers or {})})
                return with_http.getresponse().status
            finally:
                with_http.close()

        for path in ("/", "/api/snapshot", "/api/stream", "/api/map/image?map=de_mirage"):
            assert viewer_status(path) == 401
            assert viewer_status(path, credentials) == 200
        assert viewer_status("/", credentials, host="unexpected.example.ts.net") == 400
        for method, path in (("GET", "/api/funnel"), ("GET", "/api/lan"), ("POST", "/api/gsi")):
            assert viewer_status(path, {**credentials, "X-Sladar-Settings": "1"}, method) == 403

        connection = HTTPConnection(addr.hostname, addr.port, timeout=3)
        try:
            connection.request("GET", "/api/stream", headers={"Host": "radar.example.ts.net", **credentials})
            response = connection.getresponse()
            assert response.status == 200
            while (line := response.readline()) and line != b"event: radar\n":
                pass
            assert line == b"event: radar\n"
            browser.click("#funnel-enabled")
            until("Funnel stops from Hosting", lambda: text_is(browser, "#funnel-enabled", "Start Funnel"))
            response.read()
        finally:
            connection.close()

        browser.call("/window/rect", {"width": 1440, "height": 900})
        browser.click("#funnel-enabled")
        until("Funnel can be started again", lambda: text_is(
            browser, "#funnel-addresses a", "https://radar.example.ts.net"))
        assert target_file.read_text().split()[1] != child_pid
        browser.screenshot(screenshots, "hosting-desktop.png")
        os.kill(int(target_file.read_text().split()[1]), signal.SIGTERM)
        until("lost Tailscale session is reported", lambda: text_is(
            browser, "#funnel-status", "The Tailscale Funnel session ended. Check Tailscale and try again."))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", default="./build/sladar")
    parser.add_argument("--chromium", default=shutil.which("chromium") or shutil.which("google-chrome"))
    parser.add_argument("--chromedriver", default=shutil.which("chromedriver"))
    parser.add_argument("--screenshots", type=Path)
    parser.add_argument("--no-sandbox", action="store_true", help="For isolated test environments only")
    parser.add_argument("--lan", action="store_true", help="Exercise LAN sharing and simulated Tailscale Funnel hosting")
    args = parser.parse_args()
    if not args.chromium or not args.chromedriver:
        parser.error("install matching Chromium and ChromeDriver or provide their paths")
    radar_port, driver_port = available_port(), available_port()
    radar = f"http://127.0.0.1:{radar_port}"
    while driver_port == radar_port:
        driver_port = available_port()
    driver = f"http://127.0.0.1:{driver_port}"
    command = [args.binary, "--demo", "--port", str(radar_port)]
    with tempfile.TemporaryDirectory(prefix="sladar-browser-") as scratch:
        pack = Path(scratch) / "map"
        pack.mkdir()
        fixture = Path(__file__).resolve().parents[1] / "tests" / "fixtures" / "radar.png"
        shutil.copyfile(fixture, pack / "radar.png")
        (pack / "overview.json").write_text(json.dumps({
            "name": "de_synthetic", "image": "radar.png", "positionX": -100, "positionY": 200, "scale": 5,
        }))
        command += ["--maps", str(pack)]
        with process([args.chromedriver, f"--port={driver_port}"]):
            until("ChromeDriver starts", lambda: http(driver + "/status")["value"]["ready"])
            browser = Browser(driver, args.chromium, args.no_sandbox)
            try:
                with process(command) as demo:
                    until("demo HTTP starts", lambda: http(radar + "/api/health"))
                    try:
                        http(radar + "/api/map?map=de_unsupported")
                        raise AssertionError("unsupported map must return 404")
                    except HTTPError as exc:
                        assert exc.code == 404
                    if args.lan:
                        check_network(browser, radar)
                    check_motion(browser, radar)
                    check_ui(browser, radar, args.screenshots)
                    check_boxes(browser, radar)
                    demo.send_signal(signal.SIGSTOP)
                    try:
                        until("open but silent stream is stale", lambda: browser.script(
                            "return document.querySelector('#status-text').textContent === 'Stale' && "
                            "document.querySelector('#diagnostic').textContent.includes('Last snapshot')"))
                    finally:
                        demo.send_signal(signal.SIGCONT)
                    until("resumed stream is fresh", lambda: browser.script(
                        "return document.querySelector('#status-text').textContent === 'Demo'"))
                until("connection loss shown", lambda: browser.script(
                    "return document.querySelector('#status-text').textContent === 'Reconnecting'"))
                with process(command):
                    until("stream restored after server restart", lambda: browser.script(
                        "return document.querySelector('#status-text').textContent === 'Demo'"))
                token_file = Path(scratch) / "gsi-token"
                token = secrets.token_hex(24)
                token_file.write_text(token + "\n")
                token_file.chmod(0o600)
                gsi = [argument for argument in command if argument != "--demo"]
                with process(gsi):
                    until("server starts with GSI disabled", lambda: http(radar + "/api/health"))
                    browser.call("/url", {"url": radar})
                    until("Auto shows setup instructions", lambda: text_is(
                        browser, "#empty-detail", "Set up GSI and start Sladar with --gsi-token-file to use Auto."))
                with process([*gsi, "--gsi-token-file", str(token_file)]):
                    until("GSI server starts", lambda: http(radar + "/api/health"))
                    browser.call("/window/rect", {"width": 1440, "height": 900})
                    check_auto_map(browser, radar, token)
                if args.lan:
                    check_funnel(browser, radar, command, Path(scratch), args.screenshots)
            finally:
                browser.call("", method="DELETE")
    print("Chromium smoke passed at desktop and mobile widths, including automatic map selection.")


if __name__ == "__main__":
    main()
