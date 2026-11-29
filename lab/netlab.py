#!/usr/bin/env python3
"""NetLab — Mininet asosidagi vizual tarmoq laboratoriyasi (ishga tushirish nuqtasi).

    python3 -m lab.netlab                         # demo driver, http://127.0.0.1:8080
    sudo python3 -m lab.netlab --driver real      # Mininet/OVS/FRR/BMv2
    sudo python3 -m lab.netlab --driver real --host 0.0.0.0   # tarmoqqa ochiq (token bilan)
    python3 -m lab.netlab --window                # pywebview oynasida ochish
"""

import argparse
import os
import secrets
import sys
import threading
import webbrowser

_REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if _REPO not in sys.path:
    sys.path.insert(0, _REPO)

# Agar uvicorn/fastapi joriy python talqinida bo'lmasa, lab/.venv dan avtomatik foydalanish
try:
    import uvicorn  # noqa: F401
    import fastapi  # noqa: F401
except ImportError:
    _this_file = os.path.realpath(__file__)
    _lab_dir = os.path.dirname(_this_file)
    _candidates = [
        os.path.join(_lab_dir, ".venv", "bin", "python3"),
        os.path.join(_REPO, "lab", ".venv", "bin", "python3"),
        os.path.join(os.path.expanduser("~"), "mininet_test", "lab", ".venv", "bin", "python3"),
    ]
    for _venv_py in _candidates:
        if os.path.exists(_venv_py) and sys.executable != _venv_py:
            os.execv(_venv_py, [_venv_py, _this_file] + sys.argv[1:])
    raise



def main():
    ap = argparse.ArgumentParser(description="NetLab — vizual tarmoq laboratoriyasi")
    ap.add_argument("--driver", choices=["demo", "real"], default=None,
                    help="real = Mininet (root kerak); demo = simulyatsiya. "
                         "Standart: root bo'lsa va Mininet bo'lsa real, aks holda demo")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--token", default=None,
                    help="Kirish tokeni. Standart: avtomatik yaratiladi")
    ap.add_argument("--no-token", action="store_true",
                    help="Token talab qilmaslik (to'g'ridan-to'g'ri kirish)")
    ap.add_argument("--open", action="store_true", help="brauzerda ochish")
    ap.add_argument("--window", action="store_true", help="pywebview oynasida ochish (studio kabi)")
    args = ap.parse_args()

    driver = args.driver
    if driver is None:
        try:
            import mininet  # noqa: F401
            driver = "real" if hasattr(os, "geteuid") and os.geteuid() == 0 else "demo"
        except ImportError:
            driver = "demo"
    if driver == "real" and (not hasattr(os, "geteuid") or os.geteuid() != 0):
        print("XATO: real driver root talab qiladi: sudo python3 -m lab.netlab --driver real")
        sys.exit(1)

    if args.no_token or args.token == "":
        if driver == "real" and args.host not in ("127.0.0.1", "localhost", "::1"):
            print("XATO: --no-token real driver bilan faqat localhost'da ishlaydi "
                  "(aks holda tarmoqdagi istalgan kishi root terminalga kiradi). "
                  "Token ishlating yoki --host 127.0.0.1 bering.")
            sys.exit(1)
        token = None
    else:
        token = args.token or secrets.token_urlsafe(18)

    import uvicorn
    from fastapi import Request, Response
    from lab.server import create_app
    app = create_app(driver, token)

    # If token is not required, enforce Host header matches the configured host to mitigate DNS rebinding
    if token is None:
        @app.middleware("http")
        async def enforce_host_header(request: Request, call_next):
            host_header = request.headers.get("host", "").split(":")[0]
            if host_header != args.host:
                return Response(status_code=400, content="Invalid Host header")
            return await call_next(request)

    shown_host = "127.0.0.1" if args.host in ("0.0.0.0", "::") else args.host
    url = f"http://{shown_host}:{args.port}/" + (f"?token={token}" if token else "")
    print("=" * 60)
    print(f"  NetLab  |  driver: {driver}")
    print(f"  UI:     {url}")
    if token:
        print("  (token bilan himoyalangan — URL'ni boshqalarga bermang)")
    print("=" * 60)

    if args.window:
        server = uvicorn.Server(uvicorn.Config(app, host=args.host, port=args.port, log_level="warning"))
        threading.Thread(target=server.run, daemon=True).start()
        import webview
        webview.create_window("NetLab", url, width=1440, height=900, min_size=(1100, 700),
                              background_color="#070A12")
        webview.start()
        server.should_exit = True
        return
    if args.open:
        threading.Timer(1.2, lambda: webbrowser.open(url)).start()
    uvicorn.run(app, host=args.host, port=args.port, log_level="warning")


if __name__ == "__main__":
    main()
