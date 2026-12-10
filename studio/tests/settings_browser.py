"""Optional Studio settings browser regression (requires Playwright Chromium)."""

from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import threading

from playwright.sync_api import sync_playwright, expect


class QuietHandler(SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


def main():
    web = Path(__file__).resolve().parents[1] / "web"
    server = ThreadingHTTPServer(("127.0.0.1", 0), partial(QuietHandler, directory=str(web)))
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with sync_playwright() as playwright:
            browser = playwright.chromium.launch(headless=True)
            try:
                for mode in ["linux", "legacy"]:
                    cfg = {"ssh_host": "ubuntu.example", "ssh_user": "user", "ssh_pass": "",
                           "remote_repo": "/home/user/mininet_test", "wsl_distro": "Ubuntu-24.04",
                           "default_duration": 300, "default_seed": 42, "results_dir": "results", "theme": "dark"}
                    if mode == "linux":
                        cfg["ssh_transport"] = "linux"
                    context = browser.new_context(viewport={"width": 1280, "height": 960})
                    page = context.new_page()
                    errors = []
                    page.on("pageerror", lambda error: errors.append(str(error)))
                    context.add_init_script("""window.fixture = {config: CONFIG, saved: [], tested: []};
                        window.pywebview = {api: {
                          get_config: async () => window.fixture.config,
                          save_config: async (cfg) => {
                            window.fixture.saved.push(cfg);
                            Object.assign(window.fixture.config, cfg);
                            return {ok: true};
                          },
                          test_ssh: async (cfg) => {
                            window.fixture.tested.push(cfg);
                            return {ok: true, message: 'Linux test endpoint'};
                          }
                        }};""".replace("CONFIG", json.dumps(cfg)))
                    page.goto(f"http://127.0.0.1:{server.server_port}/#settings")
                    selector = page.locator("#set-ssh_transport")
                    expect(selector).to_have_value("linux" if mode == "linux" else "wsl")
                    distro = page.locator("#set-wsl_distro")
                    if mode == "linux":
                        expect(distro).to_be_hidden()
                    else:
                        expect(distro).to_be_visible()
                    selector.select_option("wsl")
                    expect(distro).to_be_visible()
                    distro.fill("Custom Ubuntu")
                    selector.select_option("linux")
                    expect(distro).to_be_hidden()
                    page.locator("#set-save-server").click()
                    page.wait_for_function("window.fixture.saved.length === 1")
                    expect(selector).to_have_value("linux")
                    expect(distro).to_have_value("Custom Ubuntu")
                    saved = page.evaluate("window.fixture.saved[0]")
                    assert saved["ssh_transport"] == "linux"
                    assert saved["remote_repo"] == "/home/user/mininet_test"
                    page.locator("#set-test").click()
                    page.wait_for_function("window.fixture.tested.length === 1")
                    assert page.evaluate("window.fixture.tested[0].ssh_transport") == "linux"
                    expect(page.locator("#set-test-result")).to_contain_text("Linux test endpoint")
                    assert not errors, errors
                    print(f"{mode}: initial mode, visibility, selection, save, connection-test payload and JS errors OK")
                    context.close()
            finally:
                browser.close()
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=5)


if __name__ == "__main__":
    main()
