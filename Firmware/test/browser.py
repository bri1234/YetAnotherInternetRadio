# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the audio test and station backup UI with a simulated HTTP server."""
from pathlib import Path
from playwright.sync_api import expect, sync_playwright

html = (Path(__file__).resolve().parents[1] / "web/index.html").read_bytes()
original = "Köln\thttps://radio.example/live\nJazz\thttp://example.org:8080/a\n".encode()
saved = []
channels = []
trials = []


def respond(route):
    if "/stream-test/" in route.request.url:
        assert route.request.method == "POST" and route.request.headers["x-radio"] == "1"
        trials.append(route.request.url.split("/")[-1])
        route.fulfill(status=204)
    elif route.request.url.endswith("/stream-tests"):
        route.fulfill(body="".join(
            f"mode={mode} state=3 station=1 ms=30000 bytes=480000 steady_Bps=16000 "
            "wait_ms=120 rssi_min=-72 yield_ms=55 heap_min=10500 block_min=4900 loop_pct=80 pump_pct=45 "
            "checked=1249 bad=0 errors=0 refills=0 empty=0\n" for mode in trials))
    elif "/audio-test/" in route.request.url:
        assert route.request.method == "POST" and route.request.headers["x-radio"] == "1"
        channels.append(route.request.url.split("/")[-1])
        route.fulfill(status=204, headers={"X-Radio-Channel": channels[-1]})
    elif route.request.url.endswith("/audio-test"):
        assert route.request.method == "GET"
        route.fulfill(status=204)
    elif route.request.url.endswith("/stations"):
        if route.request.method == "POST":
            saved.append(route.request.post_data_buffer)
            route.fulfill(status=204)
        else:
            route.fulfill(body=original, content_type="text/plain; charset=utf-8")
    else:
        route.fulfill(body=html, content_type="text/html; charset=utf-8")


with sync_playwright() as playwright:
    browser = playwright.chromium.launch()
    page = browser.new_page(viewport={"width": 360, "height": 780})
    page.route("**/*", respond)
    page.goto("http://radio.local/")
    with page.expect_download() as download:
        page.click("#export")
    backup = download.value.path().read_bytes()
    assert backup == original and download.value.suggested_filename == "stations.tsv"
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")

    def upload(data):
        with page.expect_file_chooser() as chooser:
            page.click("#import")
        chooser.value.set_files({"name": "stations.tsv", "mimeType": "text/plain", "buffer": data})
        expect(page.locator("#import")).to_be_enabled()

    for invalid in [b"", b"bad", b"\xff", original * 26, b"A\tftp://a\n",
                    b"X" * 65 + b"\thttp://a\n", b"A\thttp://a\textra\n"]:
        upload(invalid)
        expect(page.locator("#status")).to_contain_text("Ungültige")
        expect(page.locator("#save")).to_be_disabled()
        expect(page.locator(".row")).to_have_count(2)
    upload(b"\xef\xbb\xbfA\thttp://a\r\n")
    expect(page.locator(".row")).to_have_count(1)
    page.once("dialog", lambda dialog: dialog.dismiss())
    upload(backup)
    expect(page.locator(".row")).to_have_count(1)
    page.once("dialog", lambda dialog: dialog.accept())
    upload(backup)
    expect(page.locator(".row")).to_have_count(2)
    for side, label in [("left", "links"), ("right", "rechts"), ("mp3", "MP3")]:
        page.click("#" + side)
        expect(page.locator("#testStatus")).to_contain_text(label)
        expect(page.locator("#left")).to_be_disabled()
        expect(page.locator("#right")).to_be_disabled()
        expect(page.locator("#" + side)).to_be_enabled()
        expect(page.locator("#save")).to_be_enabled()
    assert channels == ["left", "right", "mp3"]
    page.click("#trials summary")
    for mode in range(1, 5):
        page.click(f'[data-mode="{mode}"]')
        expect(page.locator("#results article")).to_have_count(mode)
    expect(page.locator("#results article").first).to_contain_text("16000 B/s")
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    expect(page.locator("#results")).not_to_contain_text("undefined")
    assert not saved
    page.click("#save")
    expect(page.locator("#status")).to_have_text("Gespeichert")
    assert saved == [original]

    setup = (Path(__file__).resolve().parents[1] / "web/setup.html").read_bytes()
    attempts = []

    def portal(route):
        req = route.request
        if req.url.endswith("/networks"):
            route.fulfill(body="Küche\nStudio\n", content_type="text/plain; charset=utf-8")
        elif req.url.endswith("/wifi"):
            assert req.method == "POST" and req.headers["x-radio"] == "1"
            attempts.append(req.post_data)
            route.fulfill(status=202)
        elif req.url.endswith("/status"):
            route.fulfill(status=409 if len(attempts) == 1 else 204)
        else:
            route.fulfill(body=setup, content_type="text/html; charset=utf-8")

    page = browser.new_page(locale="de-DE", viewport={"width": 360, "height": 780})
    page.route("**/*", portal)
    page.goto("http://192.168.4.1/")
    page.select_option("#found", "Küche")
    expect(page.locator("#ssid")).to_have_value("Küche")
    page.fill("#pass", "short")
    page.click("button")
    expect(page.locator("#msg")).to_contain_text("Länge")
    assert not attempts
    page.fill("#pass", "test1234")
    page.click("button")
    expect(page.locator("#msg")).to_contain_text("erneut")
    expect(page.locator("#pass")).to_have_value("")
    page.fill("#ssid", "Other")
    page.click("button")
    expect(page.locator("#msg")).to_contain_text("Gespeichert")
    assert attempts == ["Küche\ntest1234", "Other\n"]
    browser.close()
    print("Audio, station export/import and Wi-Fi setup tests passed.")
