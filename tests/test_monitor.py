import importlib.machinery
import importlib.util
import io
import json
import unittest
import threading
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import MagicMock, patch

loader = importlib.machinery.SourceFileLoader('monitor', str(Path(__file__).parent.parent / 'bin/omamail-monitor'))
spec = importlib.util.spec_from_loader(loader.name, loader)
monitor = importlib.util.module_from_spec(spec)
loader.exec_module(monitor)


class MonitorTest(unittest.TestCase):
    def test_unseen_count_and_invalid_response(self):
        client = MagicMock()
        client.status.return_value = ('OK', [b'INBOX (UNSEEN 12)'])
        self.assertEqual(monitor.unread_count(client), 12)
        client.status.return_value = ('OK', [b'INBOX (UNSEEN nope)'])
        with self.assertRaises(RuntimeError):
            monitor.unread_count(client)

    @patch.object(monitor.imaplib, 'IMAP4_SSL')
    def test_idle_push_updates_unread(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'2'])
        client.capabilities = ('IMAP4REV1', 'IDLE')
        client.status.side_effect = [('OK', [b'INBOX (UNSEEN 0)']), ('OK', [b'INBOX (UNSEEN 1)']), RuntimeError('stop')]
        client.idle.return_value.__enter__.return_value = [('EXISTS', [b'2'])]
        out = io.StringIO()
        with redirect_stdout(out), self.assertRaisesRegex(RuntimeError, 'stop'):
            monitor.watch(('imap.example.test', 'user', 'secret', 993))
        lines = [json.loads(line) for line in out.getvalue().splitlines()]
        self.assertEqual([x['unread'] for x in lines], [0, 1])
        client.select.assert_called_once_with('INBOX', readonly=True)
        self.assertNotIn('secret', out.getvalue())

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
