"""Offline integration test: the jar contains invented values only."""
import http.cookiejar
import io
import json
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest

HELPER_PATH = Path(__file__).resolve().parents[1] / "src/services/ytm_cookies.py"
helper = runpy.run_path(str(HELPER_PATH))
Jar = helper["YoutubeDLCookieJar"]


class CookieScope(unittest.TestCase):
    def test_decoder_receives_only_public_playback_headers(self):
        headers = {"cOoKiE": "synthetic", "Authorization": "synthetic", "X-Test": "private", "User-Agent": "player", "Origin": "two\r\nheaders"}
        self.assertEqual(helper["playback_headers"](headers), "User-Agent: player\r\n")

    def test_only_youtube_session_is_forwarded(self):
        source = Jar()
        source.load(io.StringIO("# Netscape HTTP Cookie File\n"
            ".youtube.com\tTRUE\t/\tTRUE\t0\tSAPISID\tsynthetic\n"
            "www.youtube.com\tFALSE\t/\tTRUE\t0\tWATCH\twatch-only\n"
            "example.org\tFALSE\t/\tTRUE\t0\tOTHER\tunrelated\n"
            "notyoutube.com\tFALSE\t/\tTRUE\t0\tLOOKALIKE\tother\n"))
        scoped = helper["scope_session"](source)
        self.assertEqual(scoped["cookies"], {"SAPISID": "synthetic"})
        resolver = Jar()
        resolver.load(io.StringIO(scoped["jar"]))
        self.assertEqual({c.name for c in resolver}, {"SAPISID", "WATCH"})

    def test_domain_path_secure_and_expiry_boundaries_are_enforced(self):
        source = Jar()
        source.load(io.StringIO("# Netscape HTTP Cookie File\n"
            ".youtube.com\tTRUE\t/\tTRUE\t0\tSAPISID\tsynthetic\n"
            "music.youtube.com\tFALSE\t/\tTRUE\t0\tMUSIC_ROOT\tmusic-root\n"
            "music.youtube.com\tFALSE\t/youtubei\tTRUE\t0\tYTI_OK\tyti-ok\n"
            "music.youtube.com\tFALSE\t/youtubei_other\tTRUE\t0\tYTI_PREFIX\tyti-prefix\n"
            "music.youtube.com\tFALSE\t/admin\tTRUE\t0\tMUSIC_ADMIN\tadmin\n"
            "www.youtube.com\tFALSE\t/watch\tTRUE\t0\tWWW_WATCH\twatch-path\n"
            "www.youtube.com\tFALSE\t/watch_later\tTRUE\t0\tWWW_LATER\twatch-later\n"
            "accounts.youtube.com\tFALSE\t/\tTRUE\t0\tACCOUNTS\taccounts-only\n"
            "studio.youtube.com\tFALSE\t/\tTRUE\t0\tSTUDIO\tstudio-only\n"
            "youtube.com.evil.invalid\tFALSE\t/\tTRUE\t0\tEVIL\tevil\n"
            ".youtube.com\tTRUE\t/\tTRUE\t100\tEXPIRED\told\n"))
        # Host-only bare youtube.com cookie (as created by browser DB extractors) must not match subdomains.
        source.set_cookie(http.cookiejar.Cookie(
            version=0, name="HOST_BARE", value="bare", port=None, port_specified=False,
            domain="youtube.com", domain_specified=True, domain_initial_dot=False,
            path="/", path_specified=True, secure=True, expires=None, discard=False,
            comment=None, comment_url=None, rest={},
        ))
        scoped = helper["scope_session"](source, now=200)
        self.assertEqual(
            scoped["cookies"],
            {
                "SAPISID": "synthetic",
                "MUSIC_ROOT": "music-root",
                "YTI_OK": "yti-ok",
            },
        )
        resolver = Jar()
        resolver.load(io.StringIO(scoped["jar"]))
        self.assertEqual(
            {c.name for c in resolver},
            {"SAPISID", "MUSIC_ROOT", "YTI_OK", "WWW_WATCH"},
        )

    def test_synthetic_firefox_profile_exports_in_memory_without_disk_jar(self):
        import sqlite3

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            profile = tmp_path / "synthetic-profile"
            profile.mkdir()
            db_file = profile / "cookies.sqlite"
            with sqlite3.connect(db_file) as conn:
                conn.execute("PRAGMA user_version = 15")
                conn.execute(
                    "CREATE TABLE moz_cookies ("
                    "host TEXT, name TEXT, value TEXT, path TEXT, expiry INTEGER, "
                    "isSecure INTEGER, originAttributes TEXT)"
                )
                conn.executemany(
                    "INSERT INTO moz_cookies VALUES (?, ?, ?, ?, ?, ?, '')",
                    [
                        (".youtube.com", "SAPISID", "synthetic-sapisid", "/", 0, 1),
                        ("www.youtube.com", "WATCH", "synthetic-watch", "/", 0, 1),
                        ("bank.example.invalid", "BANK_SESSION", "never-touch", "/", 0, 1),
                        ("notyoutube.com", "LOOKALIKE", "never-touch-2", "/", 0, 1),
                    ],
                )

            env = {
                "PATH": "/usr/bin:/bin",
                "HOME": str(tmp_path),
                "TMPDIR": str(tmp_path),
                "XDG_RUNTIME_DIR": str(tmp_path),
            }
            proc = subprocess.run(
                [sys.executable, "-u", str(HELPER_PATH), "export"],
                input=json.dumps({"spec": f"firefox:{profile}"}).encode() + b"\n",
                capture_output=True,
                env=env,
                timeout=10,
                check=True,
            )
            payload = json.loads(proc.stdout.decode())
            self.assertTrue(payload["ok"], payload)
            self.assertEqual(payload["cookies"], {"SAPISID": "synthetic-sapisid"})
            self.assertNotIn("BANK_SESSION", payload["jar"])
            self.assertNotIn("LOOKALIKE", payload["jar"])

            # Verify no omamp cookie files or leaked jars were written anywhere in tmp/runtime dir.
            created = {p.relative_to(tmp_path).as_posix() for p in tmp_path.rglob("*") if p.is_file()}
            self.assertEqual(created, {"synthetic-profile/cookies.sqlite"})


if __name__ == "__main__":
    unittest.main()
