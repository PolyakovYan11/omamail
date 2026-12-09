import importlib.machinery
import importlib.util
import io
import json
import os
import shutil
import subprocess
import tempfile
import textwrap
import threading
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import MagicMock, patch

loader = importlib.machinery.SourceFileLoader('monitor', str(Path(__file__).parent.parent / 'bin/omamail-monitor'))
spec = importlib.util.spec_from_loader(loader.name, loader)
monitor = importlib.util.module_from_spec(spec)
loader.exec_module(monitor)


QUICKSHELL = shutil.which('quickshell')
if os.getenv('CI') and not QUICKSHELL:
    raise RuntimeError('quickshell is required in CI for monitor lifecycle tests')
OMARCHY_SHELL = Path(os.environ.get('OMARCHY_PATH', '/usr/share/omarchy')) / 'shell'


class PluginServiceTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which('quickshell') and OMARCHY_SHELL.joinpath('Ui/qmldir').exists(), 'quickshell and Omarchy shell required for widget lifecycle')
    def test_disabled_widgets_never_start_monitor(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / 'qs').symlink_to(OMARCHY_SHELL, target_is_directory=True)
            helper = tmp / 'omamail-monitor'
            helper.write_text('#!/bin/sh\necho start >> "$LOG"\nsleep 5\n')
            helper.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  QtObject { id: api; function serviceFor(id) { return null } }
                  QtObject { id: bar; property var shell: api; property bool vertical: false; property int barSize: 30 }
                  Plugin.BarWidget { id: first; bar: bar; settings: ({monitorEnabled: false}) }
                  Plugin.BarWidget { id: second; bar: bar; settings: ({monitorEnabled: false}) }
                  Timer { interval: 400; running: true; onTriggered: {
                    console.log(first.monitorStatus === "disabled" && !first.service.enabled ? "DISABLED_OK" : "FAILED")
                    Qt.quit()
                  } }
                }
            ''' % root))
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], LOG=str(tmp / 'starts'), QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp), QML2_IMPORT_PATH=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('DISABLED_OK', result.stdout + result.stderr)
            self.assertFalse((tmp / 'starts').exists())

    @unittest.skipUnless(shutil.which('quickshell') and OMARCHY_SHELL.joinpath('Ui/qmldir').exists(), 'quickshell and Omarchy shell required for widget lifecycle')
    def test_monitor_stops_after_last_widget_is_removed(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / 'qs').symlink_to(OMARCHY_SHELL, target_is_directory=True)
            helper = tmp / 'omamail-monitor'
            helper.write_text('#!/bin/sh\necho start >> "$LOG"\nexec sleep 10\n')
            helper.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  QtObject { id: hostBar; property bool vertical: false; property int barSize: 30 }
                  Loader { id: one; sourceComponent: Component { Plugin.BarWidget { bar: hostBar } } }
                  Loader { id: two; sourceComponent: Component { Plugin.BarWidget { bar: hostBar } } }
                  Timer { interval: 300; running: true; onTriggered: one.active = false }
                  Timer { interval: 500; running: true; onTriggered: {
                    if (Plugin.Service.monitor.running) console.log("ONE_OK")
                    two.active = false
                  } }
                  Timer { interval: 800; running: true; onTriggered: {
                    if (!Plugin.Service.enabled && !Plugin.Service.monitor.running) console.log("STOPPED_OK")
                    Qt.quit()
                  } }
                }
            ''' % root))
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], LOG=str(tmp / 'starts'), QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp), QML2_IMPORT_PATH=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('ONE_OK', result.stdout + result.stderr)
            self.assertIn('STOPPED_OK', result.stdout + result.stderr)
            self.assertEqual((tmp / 'starts').read_text().splitlines(), ['start'])

    @unittest.skipUnless(shutil.which('quickshell') and OMARCHY_SHELL.joinpath('Ui/qmldir').exists(), 'quickshell and Omarchy shell required for widget lifecycle')
    def test_widget_shares_service_across_bar_instances(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            helper = tmp / 'omamail-monitor'
            helper.write_text('#!/bin/sh\necho start >> "$LOG"\necho \'{"status":"online","unread":1,"accounts":[{"username":"test","unread":1}]}\'\nsleep 10\n')
            helper.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  QtObject { id: api; function serviceFor(id) { return null } }
                  QtObject { id: bar; property var shell: api; property bool vertical: false; property int barSize: 30 }
                  Plugin.BarWidget { id: first; bar: bar }
                  Plugin.BarWidget { id: second; bar: bar }
                  Timer { interval: 700; running: true; onTriggered: {
                    if (first.hasUnread && second.hasUnread && first.service === second.service) console.log("TWO_WIDGETS_OK")
                    else console.error("FAILED widget status", first.hasUnread, second.hasUnread)
                    Qt.quit()
                  } }
                }
            ''' % root))
            (tmp / 'qs').symlink_to(OMARCHY_SHELL, target_is_directory=True)
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], LOG=str(tmp / 'starts'), QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp), QML2_IMPORT_PATH=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('TWO_WIDGETS_OK', result.stdout + result.stderr)
            self.assertEqual((tmp / 'starts').read_text().splitlines(), ['start'])

    @unittest.skipUnless(shutil.which('quickshell'), 'quickshell required for plugin lifecycle')
    def test_stale_monitor_state_is_cleared_on_account_refresh(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            helper = tmp / 'omamail-monitor'
            helper.write_text('#!/bin/sh\necho \'{"status":"online","unread":3}\'\nexec sleep 10\n')
            helper.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  Component.onCompleted: Plugin.Service.setEnabled(true)
                  Timer { interval: 300; running: true; onTriggered: {
                    if (!Plugin.Service.hasUnread) console.error("FAILED setup")
                    Plugin.Service.refresh()
                    if (Plugin.Service.monitorStatus === "starting" && !Plugin.Service.hasUnread) console.log("CLEARED_OK")
                    Qt.quit()
                  } }
                }
            ''' % root))
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('CLEARED_OK', result.stdout + result.stderr)
            self.assertNotIn('FAILED setup', result.stdout + result.stderr)

    @unittest.skipUnless(shutil.which('quickshell'), 'quickshell required for plugin lifecycle')
    def test_crashed_monitor_is_retried_with_backoff(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            helper = tmp / 'omamail-monitor'
            helper.write_text('#!/bin/sh\necho start >> "$LOG"\nexit 1\n')
            helper.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  Component.onCompleted: { Plugin.Service.retryDelay = 150; Plugin.Service.setEnabled(true) }
                  Timer { interval: 100; running: true; onTriggered: {
                    if (Plugin.Service.monitorStatus === "error") console.log("ERROR_OK")
                  } }
                  Timer { interval: 650; running: true; onTriggered: Qt.quit() }
                }
            ''' % root))
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], LOG=str(tmp / 'starts'), QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('ERROR_OK', result.stdout + result.stderr)
            self.assertEqual(len((tmp / 'starts').read_text().splitlines()), 3)

    @unittest.skipUnless(shutil.which('quickshell'), 'quickshell required for plugin lifecycle')
    def test_refresh_reloads_auth_failure(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            helper = tmp / 'omamail-monitor'
            helper.write_text('#!/bin/sh\necho start >> "$LOG"\necho \'{"status":"auth_error"}\'\nexit 0\n')
            helper.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  Component.onCompleted: Plugin.Service.setEnabled(true)
                  Timer { interval: 400; running: true; onTriggered: Plugin.Service.refresh() }
                  Timer { interval: 900; running: true; onTriggered: Qt.quit() }
                }
            ''' % root))
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], LOG=str(tmp / 'starts'), QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual((tmp / 'starts').read_text().splitlines(), ['start', 'start'])

    @unittest.skipUnless(shutil.which('quickshell'), 'quickshell required for plugin lifecycle')
    def test_authentication_status_survives_network_recovery(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            helper = tmp / 'omamail-monitor'
            helper.write_text('#!/bin/sh\necho start >> "$LOG"\necho \'{"status":"auth_error"}\'\nexit 0\n')
            helper.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  Component.onCompleted: Plugin.Service.setEnabled(true)
                  Timer { interval: 400; running: true; onTriggered: Plugin.Service.networkRecovered() }
                  Timer { interval: 700; running: true; onTriggered: {
                    console.log(Plugin.Service.monitorStatus === "auth_error" ? "AUTH_OK" : "FAILED")
                    Qt.quit()
                  } }
                }
            ''' % root))
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], LOG=str(tmp / 'starts'), QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('AUTH_OK', result.stdout + result.stderr)
            self.assertNotIn('TypeError', result.stdout + result.stderr)
            self.assertEqual((tmp / 'starts').read_text().splitlines(), ['start'])

    @unittest.skipUnless(shutil.which('quickshell'), 'quickshell required for plugin lifecycle')
    def test_service_restart_respects_disable_during_exit(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            helper = tmp / 'omamail-monitor'
            helper.write_text('#!/bin/sh\necho start >> "$LOG"\nexec sleep 10\n')
            helper.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  Component.onCompleted: Plugin.Service.setEnabled(true)
                  Timer { interval: 300; running: true; onTriggered: {
                    Plugin.Service.setEnabled(false); Plugin.Service.setEnabled(true)
                  } }
                  Timer { interval: 900; running: true; onTriggered: {
                    console.log("STATUS", Plugin.Service.enabled, Plugin.Service.monitor.running)
                    if (Plugin.Service.enabled && Plugin.Service.monitor.running && Plugin.Service.monitorStatus === "starting" && !Plugin.Service.hasUnread) console.log("RESTART_OK")
                    Qt.quit()
                  } }
                }
            ''' % root))
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], LOG=str(tmp / 'starts'), QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('RESTART_OK', result.stdout + result.stderr)
            self.assertEqual((tmp / 'starts').read_text().splitlines(), ['start', 'start'])

    @unittest.skipUnless(shutil.which('quickshell'), 'quickshell required for plugin lifecycle')
    def test_shared_monitor_lifecycle(self):
        root = Path(__file__).resolve().parent.parent
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            monitor = tmp / 'omamail-monitor'
            monitor.write_text('#!/bin/sh\necho start >> "$LOG"\necho \'{"status":"online","unread":1,"accounts":[{"username":"test","unread":1}]}\'\nsleep 10\n')
            monitor.chmod(0o755)
            qml = tmp / 'shell.qml'
            qml.write_text(textwrap.dedent('''
                import QtQuick
                import Quickshell
                import "file://%s/plugin" as Plugin
                ShellRoot {
                  Component.onCompleted: Plugin.Service.setEnabled(true)
                  QtObject { id: first; property var shared: Plugin.Service }
                  QtObject { id: second; property var shared: Plugin.Service }
                  Timer { interval: 500; running: true; onTriggered: {
                    if (first.shared !== second.shared || Plugin.Service.monitorStatus !== "online" || !Plugin.Service.hasUnread)
                      console.error("FAILED sharing or status")
                    else console.log("SHARED_OK")
                    Plugin.Service.setEnabled(false)
                    Plugin.Service.applyStatus('{"status":"online","unread":4}')
                  } }
                  Timer { interval: 900; running: true; onTriggered: {
                    if (Plugin.Service.monitorStatus !== "disabled" || Plugin.Service.hasUnread) console.error("FAILED disabled")
                    else console.log("DISABLED_OK")
                    Qt.quit()
                  } }
                }
            ''' % root))
            env = os.environ.copy()
            env.update(PATH=str(tmp) + os.pathsep + env['PATH'], LOG=str(tmp / 'starts'), QT_QPA_PLATFORM='offscreen', XDG_RUNTIME_DIR=str(tmp))
            result = subprocess.run(['quickshell', '-p', str(qml)], env=env, capture_output=True, text=True, timeout=12)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('SHARED_OK', result.stderr + result.stdout)
            self.assertIn('DISABLED_OK', result.stderr + result.stdout)
            self.assertEqual((tmp / 'starts').read_text().splitlines(), ['start'])


class MainIntegrationTest(unittest.TestCase):
    def test_account_removal_refreshes_widget_without_mail_flags(self):
        source = (Path(__file__).resolve().parent.parent / 'src/main.cpp').read_text()
        self.assertIn('&Backend::accountsChanged', source)
        self.assertIn('backend.accounts()', source)

    def test_widget_refresh_is_not_wired_to_every_mail_operation(self):
        source = (Path(__file__).resolve().parent.parent / 'src/main.cpp').read_text()
        relevant = [line for line in source.splitlines() if 'QObject::connect(&backend' in line]
        self.assertEqual(len(relevant), 2, relevant)
        self.assertIn('&Backend::accountStored', relevant[0])
        self.assertIn('&Backend::accountsChanged', relevant[1])
        self.assertIn('backend.connected() || backend.retryable()', source)
        self.assertIn('backend.retryable()', source)


class MonitorTest(unittest.TestCase):
    def test_unseen_count_and_invalid_response(self):
        client = MagicMock()
        client.uid.return_value = ('OK', [b'1 42 99'])
        client.status.return_value = ('OK', [b'INBOX (UNSEEN 1)'])
        self.assertEqual(monitor.unread_count(client), 3)
        client.uid.assert_called_once_with('search', None, 'UNSEEN')
        client.status.assert_not_called()
        client.uid.return_value = ('OK', [b''])
        self.assertEqual(monitor.unread_count(client), 0)
        client.uid.return_value = ('NO', [b'error'])
        with self.assertRaises(RuntimeError):
            monitor.unread_count(client)

    @patch.object(monitor.imaplib, 'IMAP4_SSL')
    def test_idle_push_updates_unread(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'2'])
        client.capabilities = ('IMAP4REV1', 'IDLE')
        client.uid.side_effect = [('OK', [b'']), ('OK', [b'7']), RuntimeError('stop')]
        client.idle.return_value.__enter__.return_value = [('EXISTS', [b'2'])]
        out = io.StringIO()
        with redirect_stdout(out), self.assertRaisesRegex(RuntimeError, 'stop'):
            monitor.watch(('imap.example.test', 'user', 'secret', 993))
        lines = [json.loads(line) for line in out.getvalue().splitlines()]
        self.assertEqual([x['unread'] for x in lines], [0, 1])
        client.select.assert_called_once_with('INBOX', readonly=True)
        self.assertNotIn('secret', out.getvalue())

    @patch.object(monitor.imaplib, 'IMAP4_SSL')
    def test_idle_bye_reconnects_without_error_delay(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.capabilities = ('IDLE',)
        client.uid.side_effect = [('OK', [b'']), RuntimeError('did not reconnect')]
        client.idle.return_value.__enter__.return_value = [('BYE', [b'Autologout'])]
        with self.assertRaises(ConnectionAbortedError):
            monitor.watch(('host', 'user', 'secret', 993), lambda *_: None)

    @patch.object(monitor.imaplib, 'IMAP4_SSL')
    def test_idle_bye_survives_abort_when_context_exits(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.capabilities = ('IDLE',)
        client.uid.return_value = ('OK', [b''])
        idle = client.idle.return_value
        idle.__enter__.return_value = [('BYE', [b'Autologout'])]
        idle.__exit__.side_effect = monitor.imaplib.IMAP4.abort('server closed')
        with self.assertRaises(monitor.IdleBye):
            monitor.watch(('host', 'user', 'secret', 993), lambda *_: None)
        client.shutdown.assert_called_once()

    def test_idle_bye_worker_retries_without_error(self):
        reports, delays = [], []
        with patch.object(monitor, 'watch', side_effect=[monitor.IdleBye(), monitor.AuthenticationError()]):
            monitor.monitor_worker(0, ('host', 'user', 'secret', 993), lambda *args: reports.append(args), delays.append)
        self.assertEqual(delays, [1])
        self.assertEqual([row[1] for row in reports], ['auth_error'])

    def test_connection_aborted_is_a_regular_network_error(self):
        reports, delays = [], []
        with patch.object(monitor, 'watch', side_effect=[ConnectionAbortedError('network'), monitor.AuthenticationError()]):
            monitor.monitor_worker(0, ('host', 'user', 'secret', 993), lambda *args: reports.append(args), delays.append)
        self.assertEqual(delays, [60])
        self.assertEqual([row[1] for row in reports], ['error', 'auth_error'])

    @patch.object(monitor.imaplib, 'IMAP4_SSL')
    def test_auth_failure_is_not_a_connection_retry(self, factory):
        client = factory.return_value.__enter__.return_value
        client.login.side_effect = monitor.imaplib.IMAP4.error('bad password')
        with self.assertRaises(monitor.AuthenticationError):
            monitor.watch(('imap.example.test', 'user', 'secret', 993))

    def test_temporary_login_errors_are_retryable(self):
        self.assertFalse(monitor.login_error_is_permanent(monitor.imaplib.IMAP4.error('try again later')))
        self.assertFalse(monitor.login_error_is_permanent(monitor.imaplib.IMAP4.error('server busy')))
        self.assertTrue(monitor.login_error_is_permanent(monitor.imaplib.IMAP4.error('[AUTHENTICATIONFAILED] invalid credentials')))
        self.assertTrue(monitor.login_error_is_permanent(monitor.imaplib.IMAP4.error('LOGIN failed: invalid user or password')))

    @patch.object(monitor.imaplib, 'IMAP4_SSL')
    def test_temporary_login_failure_is_not_authentication_error(self, factory):
        client = factory.return_value.__enter__.return_value
        client.login.side_effect = monitor.imaplib.IMAP4.error('temporarily unavailable')
        with self.assertRaises(monitor.imaplib.IMAP4.error) as caught:
            monitor.watch(('imap.example.test', 'user', 'secret', 993))
        self.assertNotIsInstance(caught.exception, monitor.AuthenticationError)

    @patch.object(monitor.subprocess, 'run')
    def test_loads_legacy_and_multiple_profiles(self, run):
        first = {'imapHost':'imap.example.test', 'username':'one', 'password':'secret', 'imapPort':993}
        second = {'imapHost':'imap.example.test', 'username':'two', 'password':'secret2', 'imapPort':993}
        run.return_value.returncode = 0
        run.return_value.stdout = json.dumps(first).encode()
        self.assertEqual(len(monitor.load_accounts()), 1)
        run.return_value.stdout = json.dumps({'version':2, 'active':0, 'accounts':[first, second]}).encode()
        self.assertEqual([x[1] for x in monitor.load_accounts()], ['one', 'two'])

    def test_partial_reports_which_account_needs_authentication(self):
        barrier = threading.Barrier(2)
        release = threading.Event()
        def fake_watch(account, report):
            if account[1] == 'good':
                report('online', 3)
                barrier.wait(timeout=2)
                release.wait(timeout=2)
            else:
                barrier.wait(timeout=2)
                raise monitor.AuthenticationError()
            raise monitor.AuthenticationError()
        output = io.StringIO()
        def capture(event, unread=None, accounts=None, failures=None):
            print(json.dumps({'status': event, 'unread': unread, 'failures': failures}), file=output)
            if event == 'partial': release.set()
        with patch.object(monitor, 'watch', side_effect=fake_watch), patch.object(monitor, 'emit', side_effect=capture):
            monitor.monitor_accounts([('host','good','secret',993), ('host','bad','secret2',993)])
        events = [json.loads(line) for line in output.getvalue().splitlines()]
        partial = next(event for event in events if event['status'] == 'partial')
        self.assertEqual(partial['failures'], [{'username': 'bad', 'status': 'auth_error'}])

    def test_unread_counts_are_combined(self):
        barrier = threading.Barrier(2)
        def fake_watch(account, report):
            report('online', 2 if account[1] == 'one' else 3)
            barrier.wait(timeout=2)
            raise monitor.AuthenticationError()
        output = io.StringIO()
        with patch.object(monitor, 'watch', side_effect=fake_watch), redirect_stdout(output):
            monitor.monitor_accounts([('host','one','secret',993), ('host','two','secret2',993)])
        events = [json.loads(line) for line in output.getvalue().splitlines()]
        self.assertTrue(any(event.get('unread') == 5 for event in events))
        combined = next(event for event in events if event.get('unread') == 5)
        self.assertEqual(combined['accounts'], [{'username': 'one', 'unread': 2}, {'username': 'two', 'unread': 3}])
        self.assertEqual(events[-1]['status'], 'auth_error')
        self.assertNotIn('secret', output.getvalue())

    @patch.object(monitor.subprocess, 'run')
    def test_missing_account_does_not_connect(self, run):
        run.return_value.returncode = 1
        run.return_value.stderr = b''
        self.assertIsNone(monitor.load_accounts())

if __name__ == '__main__':
    unittest.main()
