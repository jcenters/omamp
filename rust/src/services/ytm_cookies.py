"""Scoped YouTube Music browser cookie extraction, resolver, and fallback stream helpers.

Extracts browser cookies in memory via yt-dlp's cookie store without ever writing
an unscoped browser cookie jar to disk.
"""
import copy
import io
import json
import os
import shutil
import sys
import time
import urllib.parse

for _candidate in (shutil.which("yt-dlp"), "/usr/bin/yt-dlp"):
    if _candidate and os.path.isfile(_candidate) and _candidate not in sys.path:
        sys.path.insert(0, _candidate)

import yt_dlp
from yt_dlp.cookies import (
    YDLLogger,
    YoutubeDLCookieJar,
    _parse_browser_specification,
    extract_cookies_from_browser,
)

AUTH_COOKIES = ("SAPISID", "__Secure-3PAPISID", "__Secure-1PAPISID")
MUSIC_URLS = (
    "https://music.youtube.com/youtubei/v1/browse",
)
RESOLVER_URLS = (
    "https://music.youtube.com/youtubei/v1/browse",
    "https://music.youtube.com/watch",
    "https://www.youtube.com/youtubei/v1/player",
    "https://www.youtube.com/watch",
)


def _domain_matches(cookie, host):
    dom = (cookie.domain or "").lower()
    host = (host or "").lower()
    if not dom or not host:
        return False
    if dom.startswith("."):
        suffix = dom[1:]
        return bool(suffix) and (host == suffix or host.endswith(dom))
    return host == dom


def _path_matches(cookie_path, req_path):
    cp = cookie_path or "/"
    if not cp.startswith("/"):
        return False
    if req_path == cp:
        return True
    return req_path.startswith(cp) and (
        cp.endswith("/") or req_path[len(cp) : len(cp) + 1] == "/"
    )


def _cookie_matches_url(cookie, url, now):
    parsed = urllib.parse.urlsplit(url)
    if cookie.secure and parsed.scheme != "https":
        return False
    if cookie.expires is not None and cookie.expires != 0 and cookie.expires <= now:
        return False
    return _domain_matches(cookie, parsed.hostname or "") and _path_matches(
        cookie.path, parsed.path or "/"
    )


def scope_session(source, *, now=None):
    """Filter a cookie jar in memory to YouTube Music API and YouTube resolver boundaries."""
    if now is None:
        now = time.time()

    music_matches = [
        cookie
        for cookie in source
        if cookie.value is not None
        and any(_cookie_matches_url(cookie, url, now) for url in MUSIC_URLS)
    ]
    music_matches.sort(key=lambda c: (len(c.path or ""), len(c.domain or "")))
    cookies = {cookie.name: cookie.value for cookie in music_matches}

    scoped_jar = YoutubeDLCookieJar()
    seen = set()
    for cookie in source:
        if any(_cookie_matches_url(cookie, url, now) for url in RESOLVER_URLS):
            key = (cookie.domain, cookie.path, cookie.name)
            if key not in seen:
                seen.add(key)
                scoped_jar.set_cookie(copy.copy(cookie))

    buf = io.StringIO()
    scoped_jar.save(buf, ignore_discard=True, ignore_expires=True)
    return {"cookies": cookies, "jar": buf.getvalue()}


def export_scoped_session(spec):
    parsed = yt_dlp.parse_options(["--cookies-from-browser", spec]).ydl_opts[
        "cookiesfrombrowser"
    ]
    if not parsed:
        raise ValueError("missing browser specification")
    browser_name, profile, keyring, container = _parse_browser_specification(*parsed)
    source = extract_cookies_from_browser(
        browser_name,
        profile,
        YDLLogger(),
        keyring=keyring,
        container=container,
    )
    return scope_session(source)


def _make_resolver(jar_text, fast):
    opts = {
        "quiet": True,
        "no_warnings": True,
        "noplaylist": True,
        "format": "bestaudio[protocol=https]/bestaudio[protocol=http]/bestaudio/best",
        "js_runtimes": {"node": {}},
    }
    if jar_text:
        opts["cookiefile"] = io.StringIO(jar_text)
    if fast:
        opts["extractor_args"] = {
            "youtube": {
                "player_client": ["web_music"],
                "player_skip": ["webpage"],
            }
        }
    return yt_dlp.YoutubeDL(opts)


def _run_export():
    line = sys.stdin.readline()
    req = json.loads(line) if line.strip() else {}
    spec = (req.get("spec") or "").strip()
    if not spec:
        print(json.dumps({"ok": False, "error": "empty browser spec"}), flush=True)
        return 1
    try:
        scoped = export_scoped_session(spec)
    except Exception as exc:
        print(json.dumps({"ok": False, "error": str(exc)[:200]}), flush=True)
        return 1
    cookies = scoped["cookies"]
    if not any(name in cookies for name in AUTH_COOKIES):
        print(
            json.dumps(
                {
                    "ok": False,
                    "error": f"No signed-in YouTube Music session found in '{spec}'",
                }
            ),
            flush=True,
        )
        return 1
    print(
        json.dumps({"ok": True, "cookies": cookies, "jar": scoped["jar"]}),
        flush=True,
    )
    return 0


def playback_headers(headers):
    # The decoder is a separate process; never pass authentication or custom headers.
    allowed = {"user-agent", "accept", "accept-language", "accept-encoding"}
    return "".join(
        f"{key}: {value}\r\n" for key, value in headers.items()
        if key.lower() in allowed and isinstance(value, str)
        and all(ord(char) >= 32 and ord(char) != 127 for char in value)
    )


def _run_resolve():
    init_line = sys.stdin.readline()
    if not init_line:
        return 0
    init = json.loads(init_line)
    jar_text = init.get("jar") or ""
    ydl_fast = _make_resolver(jar_text, True)
    ydl_fallback = _make_resolver(jar_text, False)
    for raw in sys.stdin:
        target = raw.strip()
        if not target:
            continue
        try:
            try:
                info = ydl_fast.extract_info(target, download=False)
            except Exception:
                info = ydl_fallback.extract_info(target, download=False)
            url = (info or {}).get("url") or ""
            hdr_str = playback_headers((info or {}).get("http_headers") or {})
            if url:
                print(json.dumps({"ok": True, "url": url, "headers": hdr_str}), flush=True)
            else:
                print(json.dumps({"ok": False, "error": "no url"}), flush=True)
        except Exception as exc:
            print(json.dumps({"ok": False, "error": str(exc)[:200]}), flush=True)
    return 0


def _run_stream():
    init_line = sys.stdin.readline()
    if not init_line:
        return 1
    init = json.loads(init_line)
    target = (init.get("target") or "").strip()
    if not target:
        return 1
    jar_text = init.get("jar") or ""
    opts = {
        "quiet": True,
        "no_warnings": True,
        "noplaylist": True,
        "nopart": True,
        "logtostderr": True,
        "format": "bestaudio[ext=webm]/bestaudio[ext=m4a]/bestaudio/best",
        "outtmpl": {"default": "-"},
    }
    if jar_text:
        opts["cookiefile"] = io.StringIO(jar_text)
    with yt_dlp.YoutubeDL(opts) as ydl:
        return ydl.download([target])


def main(argv=None):
    args = sys.argv[1:] if argv is None else list(argv)
    mode = args[0] if args else "resolve"
    if mode == "export":
        return _run_export()
    if mode == "resolve":
        return _run_resolve()
    if mode == "stream":
        return _run_stream()
    raise SystemExit(f"unknown mode: {mode}")


if __name__ == "__main__":
    raise SystemExit(main())
