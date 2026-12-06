import importlib.util
import unittest
from unittest.mock import MagicMock, patch
from pathlib import Path

spec = importlib.util.spec_from_file_location('mail', Path(__file__).parent.parent / 'src/mail.py')
mail = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mail)

class MailTest(unittest.TestCase):
    def setUp(self):
        self.req = {'username':'person@example.test', 'password':'secret', 'imapHost':'imap.example.test', 'imapPort':993, 'smtpHost':'smtp.example.test', 'smtpPort':587}

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_inbox_uses_read_only_and_peek(self, factory):
        client = factory.return_value.__enter__.return_value
        client.uid.side_effect = [('OK', [b'12']), ('OK', [(b'header', b'From: sender@example.test\r\nSubject: Hello\r\n\r\n')])]
        result = mail.main({**self.req, 'action':'inbox'})
        client.select.assert_called_once_with('INBOX', readonly=True)
        self.assertIn('BODY.PEEK', client.uid.call_args.args[2])
        self.assertEqual(result['messages'][0]['subject'], 'Hello')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_opening_message_marks_it_read(self, factory):
        client = factory.return_value.__enter__.return_value
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 50)']), ('OK', [(b'body', b'Content-Type: text/plain\r\n\r\nhello')])]
        result = mail.main({**self.req, 'action': 'read', 'uid': '1'})
        client.select.assert_called_once_with('INBOX', readonly=False)
        self.assertEqual(client.uid.call_args.args[2], '(BODY[])')
        self.assertEqual(result['body'], 'hello')

    @patch.object(mail.smtplib, 'SMTP')
    def test_send_requires_starttls_before_login(self, factory):
        client = factory.return_value
        self.assertTrue(mail.main({**self.req, 'action':'send', 'to':'other@example.test', 'subject':'Hello', 'body':'Hi'})['sent'])
        names = [call[0] for call in client.method_calls]
        self.assertLess(names.index('starttls'), names.index('login'))
        client.send_message.assert_called_once()

    def test_rejects_bad_uid_before_network(self):
        with self.assertRaises(ValueError):
            mail.main({**self.req, 'action':'read', 'uid':'1:5'})

if __name__ == '__main__': unittest.main()
