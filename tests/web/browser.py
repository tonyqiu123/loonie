#!/usr/bin/env python3
"""Tests the finished website in WebKit and takes pictures of it.

  browser.py SITE PICTURES      SITE is the folder that web/build.mjs wrote

It needs GTK 3 and WebKitGTK with their Python bindings, and a display (xvfb-run).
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
    ("phone", 390, 844, False, "", ""),
    ("phone-stages", 390, 844, False, "", "document.querySelector('.explorer').scrollIntoView();"),
    ("phone-ir", 390, 844, True, "", "document.querySelector('[data-stage=ir]').click(); document.querySelector('.explorer').scrollIntoView();"),
]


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

    failed = False
    for width, height in [(1440, 900), (390, 844)]:
        page = Page(width, height)
        page.open(url)
        report = page.run((HERE / "browser.js").read_text())
        print(f"{width} x {height}\n{report}")
        failed |= "FAILED" in report
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
