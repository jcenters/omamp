"""Run against a built executable: OMAMP_BIN=... python tests/test_ui_startup.py."""
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import unittest


class Startup(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.env = dict(os.environ, HOME=self.temp.name, XDG_RUNTIME_DIR=self.temp.name,
                        XDG_CONFIG_HOME=self.temp.name, XDG_DATA_HOME=self.temp.name,
                        QT_QPA_PLATFORM='offscreen', QT_QPA_PLATFORMTHEME='basic')
        self.env.pop('OMARCHY_LOOK_SCREENSHOT', None)
        self.exe = os.environ.get('OMAMP_BIN', Path(__file__).resolve().parents[1] / 'build/omamp')

    def launch(self, *paths):
        return subprocess.run([self.exe, 'open', *paths], env=self.env, capture_output=True, timeout=8)

    def test_partial_handoff_fails_without_replaying_imports(self):
        paths = [self.root / name for name in ('one', 'two', 'three')]
        for path in paths:
            path.mkdir()
        seen = []
        with socket.socket(socket.AF_UNIX) as server:
            server.bind(str(self.root / 'omamp.sock'))
            server.listen()
            server.settimeout(.2)
            done = threading.Event()

            def serve():
                while not done.is_set():
                    try:
                        conn, _ = server.accept()
                    except TimeoutError:
                        continue
                    with conn, conn.makefile('rb') as reader:
                        request = json.loads(reader.readline())
                        seen.append(request.get('path', request['op']))
                        reply = {'ok': seen[-1] != str(paths[1]), 'error': 'import rejected'}
                        conn.sendall(json.dumps(reply).encode() + b'\n')

            worker = threading.Thread(target=serve)
            worker.start()
            try:
                result = self.launch(*paths)
            finally:
                done.set()
                worker.join()
        self.assertEqual(seen, ['raise', *map(str, paths)])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(str(paths[1]).encode(), result.stderr)

    def test_lock_creation_error_is_not_success(self):
        (self.root / 'omamp.lock').mkdir()
        result = self.launch()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b'lock', result.stderr.lower())


if __name__ == '__main__':
    unittest.main()
