#!/usr/bin/env python3
"""Post a firmware announcement (a Markdown file, --file) to Discord through a channel webhook, one message per
<!-- message N --> block, each with the screenshots named in its <!-- attach: ... --> line.

    ~/.venvs/inx/bin/python tools/post_discord.py --file post.md --dry-run
    MESHSONAR_DISCORD_WEBHOOK_URL='https://discord.com/api/webhooks/...' ~/.venvs/inx/bin/python tools/post_discord.py --file post.md

The webhook URL is read only from an environment variable (default MESHSONAR_DISCORD_WEBHOOK_URL, see --env) and is
never printed. Create it in Discord: channel settings > Integrations > Webhooks > New Webhook > Copy Webhook URL.
--dry-run prints every message, its length and its attachments, checks them, and sends nothing (no URL needed).
Mentions are turned off (allowed_mentions), so the post pings nobody. Standard library only.
"""
from __future__ import annotations

import argparse
import json
import mimetypes
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LIMIT = 2000            # Discord message content limit (characters)
MAX_FILES = 10          # attachments per message
MAX_TOTAL = 25 * 1024 * 1024   # bytes per message (webhook upload limit; smaller on some servers)


def die(msg: str) -> None:
    print(f"post_discord.py: {msg}", file=sys.stderr)
    sys.exit(1)


def parse(md: str) -> list[dict]:
    parts = re.split(r"^<!-- message (\d+) -->[ \t]*\n", md, flags=re.M)
    msgs = []
    for i in range(1, len(parts), 2):
        body = parts[i + 1]
        m = re.match(r"<!-- attach:([^>]*)-->[ \t]*\n", body)
        files = [f.strip() for f in m.group(1).split(",") if f.strip()] if m else []
        text = (body[m.end():] if m else body).strip()
        msgs.append({"n": int(parts[i]), "files": files, "text": text})
    if not msgs:
        die("no '<!-- message N -->' blocks found")
    if [m["n"] for m in msgs] != list(range(1, len(msgs) + 1)):
        die(f"messages are not numbered 1..{len(msgs)}: {[m['n'] for m in msgs]}")
    return msgs


def check(msgs: list[dict], shots: Path, allow_missing: bool) -> bool:
    ok = True
    for m in msgs:
        n = len(m["text"])
        if n > LIMIT:
            print(f"  message {m['n']}: {n} characters, over Discord's {LIMIT}")
            ok = False
        if len(m["files"]) > MAX_FILES:
            print(f"  message {m['n']}: {len(m['files'])} attachments, more than {MAX_FILES}")
            ok = False
        present, total = [], 0
        for f in m["files"]:
            p = shots / f
            if p.is_file():
                present.append(p)
                total += p.stat().st_size
            else:
                print(f"  message {m['n']}: screenshot missing: {p}" + (" (skipped)" if allow_missing else ""))
                ok = ok and allow_missing
        if total > MAX_TOTAL:
            print(f"  message {m['n']}: attachments total {total} bytes, over {MAX_TOTAL}")
            ok = False
        m["paths"] = present
    return ok


def multipart(payload: dict, paths: list[Path]) -> tuple[bytes, str]:
    boundary = "----meshsonar" + uuid.uuid4().hex
    out = bytearray()

    def part(headers: str, data: bytes) -> None:
        out.extend(f"--{boundary}\r\n{headers}\r\n\r\n".encode())
        out.extend(data)
        out.extend(b"\r\n")
    part('Content-Disposition: form-data; name="payload_json"\r\nContent-Type: application/json',
         json.dumps(payload).encode())
    for i, p in enumerate(paths):
        ctype = mimetypes.guess_type(p.name)[0] or "application/octet-stream"
        part(f'Content-Disposition: form-data; name="files[{i}]"; filename="{p.name}"\r\nContent-Type: {ctype}', p.read_bytes())
    out.extend(f"--{boundary}--\r\n".encode())
    return bytes(out), f"multipart/form-data; boundary={boundary}"


def send(url: str, m: dict, username: str | None) -> str:
    payload = {"content": m["text"], "allowed_mentions": {"parse": []},
               "attachments": [{"id": i, "filename": p.name} for i, p in enumerate(m["paths"])]}
    if username:
        payload["username"] = username
    body, ctype = multipart(payload, m["paths"])
    target = url + ("&" if "?" in url else "?") + "wait=true"
    for attempt in range(5):
        req = urllib.request.Request(target, data=body, method="POST",
                                     headers={"Content-Type": ctype, "User-Agent": "MeshSonar-firmware-announce/1.0"})
        try:
            with urllib.request.urlopen(req, timeout=60) as r:
                return json.loads(r.read() or b"{}").get("id", "?")
        except urllib.error.HTTPError as e:
            text = e.read().decode("utf-8", "replace")
            if e.code == 429:
                try:
                    wait = float(json.loads(text).get("retry_after", 2))
                except (ValueError, json.JSONDecodeError):
                    wait = 2.0
                print(f"  rate limited, waiting {wait:.1f} s")
                time.sleep(wait + 0.5)
                continue
            die(f"message {m['n']}: Discord answered HTTP {e.code}: {text[:300]}")
        except urllib.error.URLError as e:
            die(f"message {m['n']}: {e.reason}")
    die(f"message {m['n']}: still rate limited after 5 tries")
    return ""


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dry-run", action="store_true", help="print what would be sent; send nothing")
    ap.add_argument("--file", required=True, help="the announcement")
    ap.add_argument("--shots", default=str(ROOT / "web" / "flasher" / "shots"), help="folder with the screenshots")
    ap.add_argument("--env", default="MESHSONAR_DISCORD_WEBHOOK_URL", help="environment variable holding the webhook URL")
    ap.add_argument("--username", help="name shown on the post (default: the webhook's own name)")
    ap.add_argument("--allow-missing", action="store_true", help="send even if some screenshots are missing")
    ap.add_argument("--only", type=int, help="send only message N (e.g. to resend one that failed)")
    a = ap.parse_args()

    msgs = parse(Path(a.file).read_text(encoding="utf-8"))
    ok = check(msgs, Path(a.shots), a.allow_missing)
    if a.only:
        msgs = [m for m in msgs if m["n"] == a.only] or die(f"no message {a.only}")

    for m in msgs:
        files = ", ".join(f"{p.name} ({p.stat().st_size // 1024} KB)" for p in m["paths"]) or "none"
        print(f"===== message {m['n']}: {len(m['text'])}/{LIMIT} characters; attachments: {files}")
        if a.dry_run:
            print(m["text"])
            print()
    if a.dry_run:
        print("DRY RUN: nothing sent." + ("" if ok else " PROBLEMS above must be fixed before sending."))
        sys.exit(0 if ok else 1)
    if not ok:
        die("fix the problems above first (or --allow-missing for missing screenshots)")

    url = os.environ.get(a.env, "").strip()
    if not url:
        die(f"set the webhook URL in the environment variable {a.env}")
    u = urllib.parse.urlparse(url)
    if u.scheme != "https" or u.hostname not in ("discord.com", "discordapp.com", "ptb.discord.com", "canary.discord.com") \
            or not u.path.startswith("/api/webhooks/"):
        die(f"{a.env} does not look like a Discord webhook URL (https://discord.com/api/webhooks/...)")
    for m in msgs:
        mid = send(url, m, a.username)
        print(f"  sent message {m['n']} (Discord message id {mid})")
        time.sleep(1.0)
    print("Done. In an Announcement channel, press Publish on each message in Discord if it should reach following servers.")


if __name__ == "__main__":
    main()
