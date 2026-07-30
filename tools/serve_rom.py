#!/usr/bin/env python3
"""Serve the installable T3 Code DS CIA and its source DSi ROM."""

from __future__ import annotations

import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from socketserver import TCPServer


class FastThreadingHTTPServer(ThreadingHTTPServer):
    """Bind without waiting for a reverse-DNS lookup of the LAN address."""

    def server_bind(self) -> None:
        TCPServer.server_bind(self)
        self.server_name = str(self.server_address[0])
        self.server_port = int(self.server_address[1])


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--file", type=Path, default=Path("t3code-ds.nds"))
    parser.add_argument("--cia", type=Path, default=Path("t3code-ds.cia"))
    parser.add_argument("--qr", type=Path, default=Path("t3code-ds-qr.png"))
    parser.add_argument(
        "--download-qr",
        type=Path,
        default=Path("t3code-ds-download-qr.png"),
    )
    args = parser.parse_args()
    rom = args.file.resolve()
    payload = rom.read_bytes()
    route = f"/{rom.name}"
    cia = args.cia.resolve()
    cia_payload = cia.read_bytes()
    cia_route = f"/{cia.name}"
    qr = args.qr.resolve()
    qr_payload = qr.read_bytes()
    qr_route = f"/{qr.name}"
    download_qr = args.download_qr.resolve()
    download_qr_payload = download_qr.read_bytes()
    download_qr_route = f"/{download_qr.name}"

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self) -> None:  # noqa: N802
            path = self.path.split("?", 1)[0]
            if path == "/":
                body = (
                    "<!doctype html><meta name=viewport "
                    "content='width=device-width,initial-scale=1'>"
                    "<title>T3 Code DS</title>"
                    "<style>body{font:20px system-ui;padding:2rem;background:#111;color:#eee}"
                    "a{color:#6ee7ff}img{display:block;max-width:90vw;background:#fff;"
                    "padding:12px;margin:1rem 0}.note{max-width:44rem;line-height:1.45}"
                    "</style><h1>T3 Code DS</h1>"
                    "<h2>Install with FBI</h2>"
                    "<p class=note>Open <strong>FBI &rarr; Remote Install &rarr; "
                    "Scan QR Code</strong>, then scan this code. It points directly "
                    "to the installable DSiWare CIA.</p>"
                    f"<a href='{qr_route}'><img src='{qr_route}' "
                    "alt='FBI install QR code'></a>"
                    f"<p><a href='{cia_route}'>Download {cia.name}</a> "
                    f"({len(cia_payload):,} bytes)</p>"
                    "<h2>Files</h2>"
                    f"<p><a href='{route}'>Download {rom.name}</a> "
                    f"({len(payload):,} bytes)</p>"
                    f"<p><a href='{download_qr_route}'>Direct-download QR</a> "
                    "(not installable by FBI)</p>"
                ).encode()
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            if path == qr_route:
                self.send_response(200)
                self.send_header("Content-Type", "image/png")
                self.send_header("Content-Length", str(len(qr_payload)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(qr_payload)
                return
            if path == download_qr_route:
                self.send_response(200)
                self.send_header("Content-Type", "image/png")
                self.send_header("Content-Length", str(len(download_qr_payload)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(download_qr_payload)
                return
            if path == cia_route:
                self.send_response(200)
                self.send_header("Content-Type", "application/x-ctr-cia")
                self.send_header(
                    "Content-Disposition",
                    f'attachment; filename="{cia.name}"',
                )
                self.send_header("Content-Length", str(len(cia_payload)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(cia_payload)
                return
            if path != route:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Disposition", f'attachment; filename="{rom.name}"')
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(payload)

        def log_message(self, fmt: str, *values: object) -> None:
            print(f"{self.client_address[0]} - {fmt % values}", flush=True)

    server = FastThreadingHTTPServer((args.bind, args.port), Handler)
    print(f"Serving {rom} on {args.bind}:{args.port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
