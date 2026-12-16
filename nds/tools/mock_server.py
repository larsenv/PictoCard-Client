#!/usr/bin/env python3
"""A stand-in for PictoCard's API (/api/v1) for trying the DS client without anything leaving the machine.

It answers meta, preview, challenge, send, verify and wii-friend like the real server: previews are drawn here
(a doodle comes back as it was sent), challenges are real proof-of-work puzzles that send checks, an email send asks
for a verification code (always 123456), and every request is logged. melonDS reaches the computer it runs on through
that computer's own network address (its 10.0.2.2 does not lead to localhost), so build the ROM with that address:

    make DEFINES='-DDEFAULT_SERVER=\\"http://192.168.1.20:8766\\" -DAUTOTEST'

and run this first:  python3 nds/tools/mock_server.py   (needs Pillow only for drawing previews)
DIFFICULTY=18 python3 nds/tools/mock_server.py   sets the proof-of-work size (default 14; the real server asks 18).
"""
import base64
import hashlib
import io
import json
import os
import secrets
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

try:
    from PIL import Image, ImageDraw
except ImportError:  # previews fall back to a plain picture
    Image = None

PORT = int(os.environ.get("PORT", "8766"))
DIFFICULTY = int(os.environ.get("DIFFICULTY", "14"))
CHALLENGES = {}
START = time.time()


def log(*a):
    print(f"[{time.time() - START:7.1f}s]", *a, flush=True)

META = {
    "name": "PictoCard", "apiVersion": 1, "minClientVersion": "1.0.0", "domain": "http://localhost",
    "wiiEnabled": True, "pictocardWiiNumber": "3312950551375680", "maxTextLength": 500,
    "cardTypes": ["card", "doodle"], "maxImageBytes": 10485760,
    "fonts": [{"id": "humming", "name": "Humming"}, {"id": "rodinntlg", "name": "Rodin NTLG"}, {"id": "seurat", "name": "Seurat"}],
    "letterheads": [{"id": f"lh-{i}", "name": f"Letterhead group {i // 2} - {i % 2 + 1}", "group": f"Letterhead group {i // 2}"} for i in range(24)],
    "expressions": [{"id": "normal", "name": "Normal"}],
}


def jpeg(img):
    out = io.BytesIO()
    img.save(out, "JPEG", quality=80)
    return base64.b64encode(out.getvalue()).decode()


def render(body, size, title):
    """A picture of what the card or letter would say, from the request"""
    if Image is None:
        return base64.b64encode(bytes.fromhex("ffd8ffe000104a46494600010100000100010000ffd9")).decode()
    dark = body.get("background") == "dark"
    img = Image.new("RGB", size, (30, 30, 40) if dark else (250, 248, 240))
    d = ImageDraw.Draw(img)
    fg = body.get("textColor") or ("#f5f5f7" if dark else "#111111")
    d.rectangle((6, 6, size[0] - 7, size[1] - 7), outline=fg, width=3)
    d.text((24, 20), title, fill=fg)
    d.text((24, 40), "from " + body.get("senderName", ""), fill=fg)
    y = 70
    for line in (body.get("cardText") or body.get("wiiCardText") or "").split("\n"):
        d.text((24, y), line, fill=fg)
        y += 14
    if body.get("image"):
        try:
            pic = Image.open(io.BytesIO(base64.b64decode(body["image"]))).convert("RGB")
            pic.thumbnail((size[0] - 60, size[1] - y - 30))
            img.paste(pic, (30, y + 10))
        except Exception as e:
            d.text((24, y + 10), f"(image: {e})", fill=fg)
    return jpeg(img)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def reply(self, status, obj):
        data = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        log(f"GET {self.path}")
        if self.path == "/api/v1/meta":
            return self.reply(200, META)
        self.reply(404, {"error": "not found"})

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        try:
            body = json.loads(self.rfile.read(n) or b"{}")
        except ValueError:
            return self.reply(400, {"error": "bad JSON"})
        route = self.path.removeprefix("/api/v1/")
        summary = {k: (v if not isinstance(v, str) or len(v) < 60 else f"<{len(v)} chars>") for k, v in body.items()}
        log(f"POST {route} ({n} bytes) {summary}")
        if route == "challenge":
            ch = secrets.token_hex(12) + "." + secrets.token_urlsafe(32)
            CHALLENGES[ch] = (body.get("purpose"), time.time())
            return self.reply(200, {"challenge": ch, "difficulty": DIFFICULTY, "expires": int((time.time() + 600) * 1000)})
        if route == "preview":
            wii = body.get("method") == "wii"
            doodle = body.get("cardType") == "doodle" and body.get("image")
            card = body["image"] if doodle else render(body, (600, 402 if body.get("image") else 272), "PictoCard")
            letters = [render(body, (512, 376), "Letter"), render({**body, "cardText": "page two"}, (512, 376), "Letter 2")] if wii else []
            return self.reply(200, {"card": card, "letter": letters, "needsImage": False})
        if route in ("send", "wii-friend"):
            p = body.get("pow") or {}
            issued = CHALLENGES.pop(p.get("challenge"), None)
            digest = hashlib.sha256(f"{p.get('challenge')}:{p.get('nonce')}".encode()).digest()
            bits = len(digest) * 8 - int.from_bytes(digest, "big").bit_length()
            log(f"   proof of work: nonce={p.get('nonce')!r} zero bits={bits} (need {DIFFICULTY}) issued={bool(issued)}")
            if not issued or bits < DIFFICULTY:
                return self.reply(400, {"error": "The anti-spam check failed."})
            if route == "wii-friend":
                return self.reply(200, {"status": "sent"})
            if body.get("method") == "email":
                return self.reply(200, {"status": "verify", "ticket": "ticket-123", "email": body.get("senderEmail", "")})
            return self.reply(200, {"status": "sent"})
        if route == "verify":
            if body.get("code") == "123456":
                return self.reply(200, {"status": "sent"})
            return self.reply(400, {"error": "That code is not right."})
        self.reply(404, {"error": "not found"})


if __name__ == "__main__":
    print(f"mock PictoCard on :{PORT}, proof of work {DIFFICULTY} bits", flush=True)
    ThreadingHTTPServer(("0.0.0.0", PORT), Handler).serve_forever()
