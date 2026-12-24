#!/usr/bin/env python3
"""Tests the finished website in WebKit and takes pictures of it.

  browser.py SITE PICTURES      SITE is the folder that web/build.mjs wrote

It needs GTK 3 and WebKitGTK with their Python bindings, Pillow, and a display (xvfb-run).
"""
import functools
import http.server
import pathlib
import sys
import threading

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("WebKit2", "4.1")
from gi.repository import GLib, Gtk, WebKit2  # noqa: E402
from PIL import Image  # noqa: E402

HERE = pathlib.Path(__file__).parent
TIMEOUT_SECONDS = 120

# name, width, height, dark, link, script to run before the picture
PICTURES = [
    ("desktop-light", 1440, 900, False, "", ""),
    ("desktop-dark", 1440, 900, True, "", ""),
    ("desktop-tree", 1440, 900, False, "#folding", ""),
    ("desktop-ir", 1440, 900, False, "#sieve", "document.querySelector('[data-stage=ir]').click(); document.querySelector('[data-version=\"5\"]').click();"),
    ("desktop-assembly", 1440, 900, True, "#sieve", "document.querySelector('[data-stage=assembly]').click();"),
    ("desktop-errors", 1440, 900, False, "#type-error", ""),
    ("menu-860", 860, 400, False, "", ""),
    ("menu-700", 700, 400, False, "", ""),
    ("menu-480", 480, 400, False, "", ""),
    ("phone", 390, 844, False, "", ""),
    ("phone-stages", 390, 844, False, "", "document.querySelector('.explorer').scrollIntoView();"),
    ("phone-ir", 390, 844, True, "", "document.querySelector('[data-stage=ir]').click(); document.querySelector('.explorer').scrollIntoView();"),
]

# The menu has three layouts, and these widths are on both sides of every change.
HEADER_WIDTHS = [1440, 861, 859, 601, 599, 390, 320]
HEADER = """
const links = [...document.querySelectorAll(".top a")];
const boxes = links.map((link) => link.getBoundingClientRect());
for (let i = 0; i < links.length; ++i) {
  for (let j = i + 1; j < links.length; ++j) {
    const [a, b] = [boxes[i], boxes[j]];
    const apart = a.right <= b.left || b.right <= a.left || a.bottom <= b.top || b.bottom <= a.top;
    if (!apart) return `FAILED  "${links[i].textContent}" covers "${links[j].textContent}"`;
  }
}
if (document.documentElement.scrollWidth > innerWidth) return "FAILED  the page is too wide";
return "ok      every link of the menu has its own place";
"""

# The film for the README: one line of a program on its way through the compiler.
FILM_PROGRAM = """\
fn total(prices: [int]) -> int {
  let sum = 0;
  for i in 0..len(prices) {
    sum += prices[i] * 100;
  }
  return sum;
}

let prices = [3, 1, 4, 1, 5];
print("total", total(prices));
"""
FILM_LINE = 4
# The stage, the version of it (part of the title of its button), and seconds on the screen.
FILM = [("tokens", "", 2.2), ("tree", "Checked", 2.2), ("bytecode", "Compiled", 2.6),
        ("bytecode", "peephole", 2.6), ("ir", "lower", 2.6), ("ir", "mem2reg", 2.6),
        ("ir", "check-elimination", 2.6), ("ir", "LAST", 2.6), ("assembly", "arm64", 3),
        ("assembly", "x86-64", 3)]
FILM_STEP = """
document.querySelector(`[data-stage=${stage}]`).click();
const buttons = [...document.querySelectorAll("[data-version]")];
const button = title === "LAST" ? buttons.at(-1) : buttons.find((b) => b.textContent.includes(title));
if (title && !button) throw new Error(`${stage} has no version ${title}`);
button?.click();
const line = document.querySelector(".gutter").children[LINE - 1].getBoundingClientRect();
document.querySelector("#editor textarea").dispatchEvent(new PointerEvent("pointermove",
  { bubbles: true, pointerType: "mouse", clientX: line.right + 40, clientY: line.top + 5 }));
const row = document.querySelector("#stage .row.on");
if (!row) throw new Error(`nothing in ${stage} ${title} comes from line LINE`);
row.scrollIntoView({ block: "center" });
document.querySelector(".playground").scrollIntoView();
scrollBy(0, -12);
await new Promise((done) => setTimeout(done, 300));
return "ready";
"""


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


def serve(folder):
    handler = functools.partial(QuietHandler, directory=folder)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return f"http://127.0.0.1:{server.server_port}/"


class Page:
    """One WebKit view of a given size. Every method waits for its result."""

    def __init__(self, width, height, dark=False):
        Gtk.Settings.get_default().set_property("gtk-application-prefer-dark-theme", dark)
        self.loop = GLib.MainLoop()
        self.window = Gtk.OffscreenWindow()
        self.window.set_default_size(width, height)
        self.view = WebKit2.WebView()
        self.view.get_settings().set_enable_write_console_messages_to_stdout(True)
        self.view.connect("load-changed", self.load_changed)
        self.window.add(self.view)
        self.window.show_all()

    def load_changed(self, view, event):
        if event == WebKit2.LoadEvent.FINISHED:
            self.loop.quit()

    def wait(self):
        timer = GLib.timeout_add_seconds(TIMEOUT_SECONDS, lambda: sys.exit("timed out"))
        self.loop.run()
        GLib.source_remove(timer)

    def open(self, url):
        self.view.load_uri(url)
        self.wait()

    def run(self, script):
        """Runs the body of an async function and returns the text it returns."""
        result = []

        def done(view, task):
            try:
                result.append(view.call_async_javascript_function_finish(task).to_string())
            except GLib.Error as error:
                result.append(f"FAILED  {error.message}")
            self.loop.quit()

        self.view.call_async_javascript_function(script, -1, None, None, None, None, done)
        self.wait()
        return result[0]

    def picture(self, path):
        def done(view, task):
            view.get_snapshot_finish(task).write_to_png(str(path))
            self.loop.quit()

        self.view.get_snapshot(WebKit2.SnapshotRegion.VISIBLE, WebKit2.SnapshotOptions.NONE, None, done)
        self.wait()


def film(url, folder):
    page = Page(1180, 640)
    page.open(url)
    page.run(READY.replace("SCRIPT", """
        const input = document.querySelector("#editor textarea");
        input.value = `PROGRAM`;
        input.dispatchEvent(new Event("input", { bubbles: true }));
        await new Promise((done) => setTimeout(done, 1000));
        document.querySelector("#run").click();
        await new Promise((done) => setTimeout(done, 1000));""".replace("PROGRAM", FILM_PROGRAM)))
    frames = []
    for number, (stage, title, _) in enumerate(FILM):
        script = f'const stage = "{stage}", title = "{title}";' + FILM_STEP.replace("LINE", str(FILM_LINE))
        answer = page.run(script)
        if answer != "ready":
            return answer
        page.picture(folder / f"film-{number}.png")
        frames.append(Image.open(folder / f"film-{number}.png").convert("RGB").quantize(128, dither=0))
    frames[0].save(folder / "explorer.gif", save_all=True, append_images=frames[1:], loop=0,
                   duration=[int(seconds * 1000) for _, _, seconds in FILM])
    return f"ok      the film has {len(frames)} pictures"


READY = """
while (!/^(All stages|Line)/.test(document.querySelector('#compile-time').textContent)
    || /^(Running|)$/.test(document.querySelector('#run-state').textContent)) {
  await new Promise((done) => setTimeout(done, 50));
}
await document.fonts.ready;
SCRIPT
await new Promise((done) => setTimeout(done, 300));
return 'ready';
"""


def main():
    site, pictures = sys.argv[1], pathlib.Path(sys.argv[2])
    pictures.mkdir(parents=True, exist_ok=True)
    url = serve(site)
    for name, width, height, dark, link, script in PICTURES:
        page = Page(width, height, dark)
        page.open(url + link)
        page.run(READY.replace("SCRIPT", script))
        page.picture(pictures / f"{name}.png")

    report = film(url, pictures)
    print(report)
    failed = "FAILED" in report
    for width in HEADER_WIDTHS:
        page = Page(width, 844)
        page.open(url)
        report = page.run(HEADER)
        print(f"{width} wide: {report}")
        failed |= "FAILED" in report
    for width, height in [(1440, 900), (390, 844)]:
        page = Page(width, height)
        page.open(url)
        report = page.run((HERE / "browser.js").read_text())
        print(f"{width} x {height}\n{report}")
        failed |= "FAILED" in report
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
