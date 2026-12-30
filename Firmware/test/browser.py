# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the audio test and station backup UI with a simulated HTTP server."""
from pathlib import Path
from playwright.sync_api import expect, sync_playwright

html = (Path(__file__).resolve().parents[1] / "web/index.html").read_bytes()
original = "Köln\thttps://radio.example/live\nJazz\thttp://example.org:8080/a\n".encode()
saved = []
channels = []
trials = []
titles = ["0"]
buttons = ["0321"]
eq = ["0,0,0,0"]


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
    elif "/titles/" in route.request.url:
        assert route.request.method == "POST" and route.request.headers["x-radio"] == "1"
        titles.append(route.request.url.split("/")[-1])
        route.fulfill(status=204)
    elif "/eq/" in route.request.url:
        assert route.request.method == "POST" and route.request.headers["x-radio"] == "1"
        enabled, *levels = route.request.url.split("/eq/")[1].split("/")
        eq.append(",".join([enabled] + [str(int(x)-12) for x in levels]))
        route.fulfill(status=204)
    elif "/buttons/" in route.request.url:
        assert route.request.method == "POST" and route.request.headers["x-radio"] == "1"
        buttons.append(route.request.url.split("/")[-1])
        route.fulfill(status=204)
    elif route.request.url.endswith("/stations"):
        if route.request.method == "POST":
            saved.append(route.request.post_data_buffer)
            route.fulfill(status=204)
        else:
            route.fulfill(body=original, headers={"X-Radio-Buttons": buttons[-1], "X-Radio-EQ": eq[-1], "X-Radio-Titles": titles[-1]}, content_type="text/plain; charset=utf-8")
    else:
        route.fulfill(body=html, content_type="text/html; charset=utf-8")


with sync_playwright() as playwright:
    browser = playwright.chromium.launch()
    page = browser.new_page(viewport={"width": 360, "height": 780})
    page.route("**/*", respond)
    page.goto("http://radio.local/")
    assert page.locator("main > section, main > details").evaluate_all(
        "nodes => nodes.map(n => n.id || n.className)"
    ) == ["list", "eq", "display", "buttons", "audio-test", "trials"]
    page.click("#eq summary")
    page.click("#display summary")
    expect(page.locator("#titles")).not_to_be_checked()
    page.check("#titles")
    expect(page.locator("#titlesStatus")).to_have_text("Gespeichert")
    page.reload()
    page.click("#display summary")
    expect(page.locator("#titles")).to_be_checked()
    page.uncheck("#titles")
    expect(page.locator("#titlesStatus")).to_have_text("Gespeichert")
    assert titles == ["0", "1", "0"]
    page.click("#display summary")
    page.click("#eq summary")
    bass = page.locator("#bands input").first
    expect(bass).to_be_disabled()
    page.check("#eqOn")
    with page.expect_response("**/eq/1/18/12/12"):
        bass.press("End")
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    page.reload()
    page.click("#eq summary")
    expect(bass).to_have_value("6")
    with page.expect_response("**/eq/1/06/12/12"):
        bass.press("Home")
    expect(bass).to_have_value("-6")
    with page.expect_response("**/eq/1/12/12/12"):
        page.click("#eqReset")
    with page.expect_response("**/eq/0/12/12/12"):
        page.uncheck("#eqOn")
    page.click("#eq summary")
    page.click("#buttons summary")
    pins = page.locator("#pins select")
    for i, action in enumerate(["Vorheriger Sender", "Leiser", "Lauter", "Nächster Sender"]):
        expect(pins.nth(i).locator("option:checked")).to_have_text(action)
    pins.nth(0).select_option("3")
    expect(pins.nth(1)).to_have_value("0")
    assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
    page.click("#saveButtons")
    expect(page.locator("#buttonStatus")).to_have_text("Gespeichert")
    page.reload()
    page.click("#buttons summary")
    expect(pins.nth(0)).to_have_value("3")
    page.click("#resetButtons")
    assert buttons == ["0321", "3021"]
    page.click("#saveButtons")
    expect(page.locator("#buttonStatus")).to_have_text("Gespeichert")
    assert buttons[-1] == "0321" and not saved
    page.click("#buttons summary")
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
