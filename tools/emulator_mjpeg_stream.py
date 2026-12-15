#!/usr/bin/env python3
"""Token-protected live Android Emulator screen stream (multipart PNG)."""
import argparse
import subprocess
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse

BOUNDARY = b"frame"

def capture():
    p = subprocess.run(
        ["adb", "exec-out", "screencap", "-p"],
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=10,
        check=False,
    )
    return p.stdout if p.returncode == 0 and p.stdout.startswith(b"\x89PNG\r\n\x1a\n") else None

class Handler(BaseHTTPRequestHandler):
    token = ""

    def log_message(self, *_):
        pass

    def do_GET(self):
        prefix = "/" + self.token
        path = urlparse(self.path).path
        if path == prefix + "/":
            body = ("""<!doctype html><html><head><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Android Emulator Live</title><style>body{margin:0;background:#111;color:#eee;font:16px sans-serif;text-align:center}
img{display:block;width:100%;height:auto;max-height:92vh;object-fit:contain}</style></head>
<body><p>Live Android Emulator</p><img src="/TOKEN/stream.mjpg" alt="Live emulator screen"></body></html>""".replace("TOKEN", self.token)).encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if path != prefix + "/stream.mjpg":
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=frame")
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate")
        self.send_header("Connection", "close")
        self.end_headers()
        try:
            while True:
                frame = capture()
                if frame:
                    self.wfile.write(b"--" + BOUNDARY + b"\r\n")
                    self.wfile.write(b"Content-Type: image/png\r\n")
                    self.wfile.write(b"Content-Length: " + str(len(frame)).encode() + b"\r\n\r\n")
                    self.wfile.write(frame + b"\r\n")
                    self.wfile.flush()
                time.sleep(0.25)
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            return

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--token", required=True)
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    Handler.token = args.token
    ThreadingHTTPServer(("0.0.0.0", args.port), Handler).serve_forever()

if __name__ == "__main__":
    main()
