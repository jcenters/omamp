"""Integration test: /usr/bin/python tests/test_ui_portal.py (Qt6 dev tools, PyGObject)."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from gi.repository import Gio, GLib

SRC = Path(__file__).resolve().parents[1] / 'src'
SERVICE = 'org.freedesktop.portal.Desktop'
REQUEST = 'org.freedesktop.portal.Request'
ROOT = '/org/freedesktop/portal/desktop'


def portal():
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    held = set()
    chooser = Gio.DBusNodeInfo.new_for_xml('''<node><interface name="org.freedesktop.portal.FileChooser">
      <method name="OpenFile"><arg type="s" direction="in"/><arg type="s" direction="in"/>
      <arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method></interface></node>''')
    req = Gio.DBusNodeInfo.new_for_xml(f'<node><interface name="{REQUEST}"><method name="Close"/></interface></node>')

    def close(conn, sender, path, interface, method, args, call):
        held.discard(path)
        call.return_value(None)

    def open_file(conn, sender, path, interface, method, args, call):
        _, title, options = args.unpack()
        handle = ROOT + '/request/' + sender[1:].replace('.', '_') + '/' + options['handle_token']
        if title == 'hold':
            held.add(handle)
            bus.register_object(handle, req.interfaces[0], close, None, None)
        else:
            folder = '/still-open' if held else '/chosen'
            conn.emit_signal(sender, handle, REQUEST, 'Response', GLib.Variant('(ua{sv})',
                             (0, {'uris': GLib.Variant('as', ['file://' + folder])})))
        call.return_value(GLib.Variant('(o)', (handle,)))

    bus.register_object(ROOT, chooser.interfaces[0], open_file, None, None)
    Gio.bus_own_name_on_connection(bus, SERVICE, Gio.BusNameOwnerFlags.NONE,
                                   lambda *_: print('ready', flush=True), None)
    GLib.MainLoop().run()


CLIENT = '''#include "portalfilepicker.h"
#include <QCoreApplication>
#include <QTimer>
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    PortalFilePicker picker;
    QObject::connect(&picker, &PortalFilePicker::folderChosen, &app,
        [&](const QString &path) { app.exit(path == "/chosen" ? 0 : 2); });
    picker.chooseFolder("hold");
    picker.chooseFolder("early");
    QTimer::singleShot(2000, &app, [&] { app.exit(3); });
    return app.exec();
}'''


if __name__ == '__main__':
    if sys.argv[1:] == ['portal']:
        portal()
    elif sys.argv[1:] == ['client']:
        with subprocess.Popen([sys.executable, __file__, 'portal'], stdout=subprocess.PIPE) as proc:
            try:
                assert proc.stdout.readline().strip() == b'ready'
                subprocess.run([os.environ['PORTAL_TEST_CLIENT']], check=True, timeout=6)
            finally:
                proc.terminate()
    else:
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / 'client.cpp').write_text(CLIENT)
            libexec = subprocess.check_output(['pkg-config', '--variable=libexecdir', 'Qt6Core'], text=True).strip()
            subprocess.run([libexec + '/moc', SRC / 'portalfilepicker.h', '-o', tmp / 'moc.cpp'], check=True)
            flags = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'Qt6DBus'], text=True).split()
            subprocess.run(['c++', '-std=c++17', '-I', SRC, tmp / 'client.cpp', tmp / 'moc.cpp',
                            SRC / 'portalfilepicker.cpp', *flags, '-o', tmp / 'client'], check=True)
            subprocess.run(['dbus-run-session', '--', sys.executable, __file__, 'client'], check=True,
                           timeout=12, env=dict(os.environ, PORTAL_TEST_CLIENT=str(tmp / 'client')))
            print('PASS: early response received and superseded request closed')
