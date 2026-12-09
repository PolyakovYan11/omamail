import importlib.util
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('audit_mail', Path(__file__).parent.parent / 'src/mail.py')
mail = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mail)


class AuditTest(unittest.TestCase):
    def setUp(self):
        self.req = {'username': 'person@example.test', 'password': 'test', 'imapHost': 'invalid.test', 'imapPort': 993, 'smtpHost': 'invalid.test', 'smtpPort': 465}

    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_username_without_email_does_not_send_invalid_sender(self, smtp):
        with self.assertRaisesRegex(ValueError, 'sender'):
            mail.main({**self.req, 'username': 'login-only', 'action': 'send', 'to': 'a@example.test'})
        smtp.assert_not_called()

    @patch.object(mail, 'save_sent_copy', return_value=(False, ''))
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_sender_address_can_differ_from_login(self, smtp, saved):
        mail.main({**self.req, 'username': 'login-only', 'from': 'sender@example.test', 'action': 'send', 'to': 'a@example.test'})
        self.assertEqual(str(smtp.return_value.send_message.call_args.args[0]['From']), 'sender@example.test')
        smtp.return_value.login.assert_called_once_with('login-only', 'test')

    @patch.object(mail, 'save_sent_copy', return_value=(False, ''))
    @patch.object(mail.smtplib, 'SMTP')
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_smtps_can_use_nonstandard_port(self, ssl_factory, starttls_factory, saved):
        result = mail.main({**self.req, 'action': 'send', 'to': 'a@example.test', 'smtpPort': 1465, 'smtpSecurity': 'ssl'})
        self.assertTrue(result['sent'])
        ssl_factory.assert_called_once()
        starttls_factory.assert_not_called()

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_missing_size_rejected_for_attachment_and_forward(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.return_value = ('OK', [None])
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(RuntimeError, 'fetch'):
                mail.main({**self.req, 'action': 'attachment', 'uid': '1', 'index': 0, 'path': os.path.join(directory, 'x')})
        with self.assertRaisesRegex(RuntimeError, 'Original message'):
            mail.main({**self.req, 'action': 'send', 'to': 'a@example.test', 'forwardAttachments': {'uid': '1', 'folder': 'INBOX', 'indices': [0]}})

    def test_literal_mailbox_rejects_control_characters(self):
        entries = [(b'(\\Trash) "/" {9}', b'Bad\r\nName')]
        self.assertEqual(list(mail.normalized_entries(entries)), [])
        self.assertIsNone(mail.trash_from_entries(entries))

    @patch.object(mail, 'save_sent_copy', return_value=(False, ''))
    @patch.object(mail.smtplib, 'SMTP_SSL')
    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_forward_multipart_delivery_status(self, factory, smtp, saved):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        raw = (b'Content-Type: multipart/report; boundary="b"\r\n\r\n--b\r\nContent-Type: text/plain\r\n\r\nnotice\r\n'
               b'--b\r\nContent-Type: message/delivery-status\r\nContent-Disposition: attachment; filename="report.txt"\r\n\r\n'
               b'Action: failed\r\nStatus: 5.0.0\r\n\r\n--b--\r\n')
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 300)']), ('OK', [(b'body', raw)])]
        result = mail.main({**self.req, 'action': 'send', 'to': 'a@example.test', 'forwardAttachments': {'uid': '1', 'folder': 'INBOX', 'indices': [0]}})
        self.assertTrue(result['sent'])
        smtp.return_value.send_message.assert_called_once()
        smtp.return_value.send_message.call_args.args[0].as_bytes()

    def test_summary_fetch_omits_unused_size(self):
        from unittest.mock import MagicMock
        client = MagicMock(); client.uid.return_value = ('OK', [])
        mail.fetch_summaries(client, [b'1'], set())
        self.assertNotIn('RFC822.SIZE', client.uid.call_args.args[2])

    @patch.object(mail, 'save_sent_copy', side_effect=OSError('copy failed'))
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_sent_copy_exception_never_reclassifies_success(self, smtp, saved):
        smtp.return_value.send_message.return_value = {}
        result = mail.main({**self.req, 'action': 'send', 'to': 'a@example.test'})
        self.assertTrue(result['sent'])
        self.assertIn('copy failed', result['sentCopyError'])
        smtp.return_value.send_message.assert_called_once()

    def test_utf8_literal_folder_and_namespaced_fallback(self):
        from unittest.mock import MagicMock
        client = MagicMock()
        client.list.return_value = ('OK', [(b'(\\Trash) "/" {14}', 'Корзина'.encode()), b'() "." INBOX.Sent'])
        folders = mail.list_folders(client)
        self.assertEqual([f['special'] for f in folders], ['trash', ''])
        self.assertEqual(folders[0]['label'], 'Корзина')
        self.assertEqual(mail.find_folder(client, b'\\sent', mail.SENT_FALLBACK_NAMES), 'INBOX.Sent')
        self.assertEqual(mail.decode_utf7(mail.unquote(folders[0]['name'])), 'Корзина')
        self.assertTrue(folders[0]['name'].isascii())

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_search_reports_truncated_and_missing_sorted_uids(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.list.return_value = ('OK', [])
        ids = b' '.join(str(i).encode() for i in range(201, 0, -1))
        client.uid.side_effect = [('OK', [ids])] + [('OK', [])] * 4
        result = mail.main({**self.req, 'action': 'search', 'query': 'x'})
        self.assertEqual(result['searchOmitted'], 201)
        self.assertTrue(result['searchIncomplete'])
        fetch_ids = b','.join(call.args[1] for call in client.uid.call_args_list if call.args[0] == 'fetch').split(b',')
        self.assertEqual(len(fetch_ids), 200)
        self.assertNotIn(b'1', fetch_ids)
        self.assertIn(b'201', fetch_ids)

    def test_protocol_error_classification(self):
        refused = mail.smtplib.SMTPRecipientsRefused({'bad@example.test': (550, b'no user')})
        result = mail.error_result(refused)
        self.assertFalse(result['connection_error'])
        self.assertIn('bad@example.test', result['error'])
        self.assertIn('550', result['error'])
        self.assertTrue(mail.error_result(mail.smtplib.SMTPServerDisconnected('lost'))['connection_error'])
        self.assertTrue(mail.error_result(mail.smtplib.SMTPAuthenticationError(535, b'bad'))['authentication_error'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_imap_login_refusal_is_authentication_error(self, factory):
        client = factory.return_value.__enter__.return_value
        client.login.side_effect = mail.imaplib.IMAP4.error('bad credentials')
        try:
            mail.main({**self.req, 'action': 'inbox'})
        except Exception as exc:
            self.assertTrue(mail.error_result(exc)['authentication_error'])
        else:
            self.fail('Login failure must propagate')

    @patch.object(mail, 'save_sent_copy', return_value=(False, ''))
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_smtp_quit_failure_after_send_still_reports_success(self, smtp, saved):
        smtp.return_value.quit.side_effect = mail.smtplib.SMTPServerDisconnected('quit failed')
        smtp.return_value.send_message.return_value = {}
        result = mail.main({**self.req, 'action': 'send', 'to': 'a@example.test'})
        self.assertTrue(result['sent'])
        smtp.return_value.send_message.assert_called_once()
        smtp.return_value.quit.assert_called_once()

    @patch.object(mail.smtplib, 'SMTP')
    def test_starttls_failure_closes_smtp(self, smtp):
        smtp.return_value.starttls.side_effect = OSError('failed')
        with self.assertRaises(OSError):
            mail.main({**self.req, 'smtpPort': 587, 'action': 'send', 'to': 'a@example.test'})
        smtp.return_value.close.assert_called_once()

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_ascii_search_retries_badcharset_status(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'0'])
        client.uid.side_effect = [('NO', [b'BADCHARSET']), ('OK', [b''])]
        client.list.return_value = ('OK', [])
        self.assertEqual(mail.main({**self.req, 'action': 'search', 'query': 'hello'})['messages'], [])
        self.assertEqual(client.uid.call_args_list[1].args, ('search', 'TEXT', '"hello"'))

    @patch.object(mail.smtplib, 'SMTP_SSL')
    @patch.object(mail, 'save_sent_copy', return_value=(False, ''))
    def test_from_header_strips_newlines(self, saved, smtp):
        with self.assertRaisesRegex(ValueError, 'sender'):
            mail.main({**self.req, 'username': 'user@example.test\r\nX-Evil: yes', 'action': 'send', 'to': 'a@example.test'})
        smtp.assert_not_called()

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_multiple_address_headers_are_preserved(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 100)']), ('OK', [(b'body', b'To: a@example.test\r\nTo: b@example.test\r\nCc: c@example.test\r\nCc: d@example.test\r\nReply-To: e@example.test\r\nReply-To: f@example.test\r\n\r\nhi')])]
        result = mail.main({**self.req, 'action': 'read', 'uid': '1'})
        self.assertEqual(result['to'], ['a@example.test', 'b@example.test'])
        self.assertEqual(result['cc'], ['c@example.test', 'd@example.test'])
        self.assertEqual(result['replyTo'], ['e@example.test', 'f@example.test'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_empty_search_none_is_empty(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'0'])
        client.uid.side_effect = [('OK', [None]), ('OK', [None])]
        client.list.return_value = ('OK', [])
        self.assertEqual(mail.main({**self.req, 'action': 'inbox'})['messages'], [])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_missing_size_is_reported(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'0'])
        client.uid.return_value = ('OK', [None])
        with self.assertRaisesRegex(RuntimeError, 'unavailable'):
            mail.main({**self.req, 'action': 'read', 'uid': '1'})

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_read_ignores_untagged_responses(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [None, b'1 (rfc822.size 100)']), ('OK', [b'1 (FLAGS (\\Seen))', (b'1 BODY[]', b'\r\nhello')])]
        self.assertEqual(mail.main({**self.req, 'action': 'read', 'uid': '1'})['body'], 'hello')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_read_checks_actual_length(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 1)']), ('OK', [(b'body', b'\r\noversized')])]
        with patch.object(mail, 'MAX_MESSAGE_BYTES', 8), self.assertRaisesRegex(RuntimeError, 'larger'):
            mail.main({**self.req, 'action': 'read', 'uid': '1'})

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_attachment_replace_failure_preserves_destination(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        raw = b'Content-Type: text/plain\r\nContent-Disposition: attachment; filename="x"\r\n\r\nnew'
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 100)']), ('OK', [(b'body', raw)])]
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / 'x'; target.write_bytes(b'old')
            with patch.object(mail.os, 'replace', side_effect=OSError('disk failure')), self.assertRaises(OSError):
                mail.main({**self.req, 'action': 'attachment', 'uid': '1', 'index': 0, 'path': str(target)})
            self.assertEqual(target.read_bytes(), b'old')
            self.assertEqual(sorted(os.listdir(directory)), ['x'])

    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_local_attachment_real_size_is_bounded(self, smtp):
        with tempfile.NamedTemporaryFile() as file:
            file.write(b'123456789'); file.flush()
            with patch.object(mail, 'MAX_ATTACHMENT_BYTES', 5), patch.object(mail.os.path, 'getsize', return_value=0), self.assertRaisesRegex(RuntimeError, 'larger'):
                mail.main({**self.req, 'action': 'send', 'to': 'a@example.test', 'attachments': [file.name]})
        smtp.assert_not_called()

    def test_safe_attachment_names(self):
        from unittest.mock import MagicMock
        for source in ('..', '.', 'foo/..', '\x00\u202e'):
            part = MagicMock(); part.get_filename.return_value = source
            self.assertEqual(mail.attachment_name(part, 0), 'attachment-1.bin')
        part = MagicMock(); part.get_filename.return_value = 'x\u202egpj.exe'
        self.assertEqual(mail.attachment_name(part, 0), 'xgpj.exe')

    def test_multipart_delivery_status_attachment(self):
        import email.policy
        raw = (b'Content-Type: multipart/report; boundary="b"\r\n\r\n--b\r\nContent-Type: text/plain\r\n\r\nnotice\r\n'
               b'--b\r\nContent-Type: message/delivery-status\r\nContent-Disposition: attachment; filename="report.txt"\r\n\r\n'
               b'Action: failed\r\nStatus: 5.0.0\r\n\r\n--b--\r\n')
        msg = mail.email.message_from_bytes(raw, policy=email.policy.default)
        payload = mail.attachment_payload(mail.attachment_parts(msg)[0])
        self.assertIn(b'Action: failed', payload)

    def test_unclosed_head_does_not_hide_body(self):
        self.assertEqual(mail.html_to_text('<head><title>hidden</title><body><p>Visible</p></body>'), 'Visible')

    def test_untagged_flags_belong_to_other_message(self):
        from unittest.mock import MagicMock
        client = MagicMock()
        client.uid.return_value = ('OK', [(b'1 (UID 12 BODY[HEADER] {4}', b'\r\n'), b'2 (UID 99 FLAGS (\\Seen \\Flagged))'])
        messages, _ = mail.fetch_summaries(client, [b'12'], {b'12'})
        self.assertTrue(messages[0]['unread'])
        self.assertFalse(messages[0]['flagged'])

    def test_fetch_trailing_uid_and_flags(self):
        from unittest.mock import MagicMock
        client = MagicMock()
        client.uid.return_value = ('OK', [(b'1 (BODY[HEADER] {12}', b'Subject: Hi\r\n\r\n'), b' UID 12 FLAGS (\\Flagged))'])
        messages, received = mail.fetch_summaries(client, [b'12'], set())
        self.assertEqual(received, {b'12'})
        self.assertTrue(messages[0]['unread'])
        self.assertTrue(messages[0]['flagged'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_select_rejection_for_existing_folder_stays_error(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('NO', [b'permission denied'])
        client.list.return_value = ('OK', [b'() "/" Gone'])
        with self.assertRaisesRegex(RuntimeError, 'folder'):
            mail.main({**self.req, 'action': 'inbox', 'folder': 'Gone'})
        client.uid.assert_not_called()

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_inbox_select_error_recovers_if_imaplib_raises(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.side_effect = mail.imaplib.IMAP4.error('SELECT failed')
        client.list.return_value = ('OK', [b'() "/" INBOX'])
        result = mail.main({**self.req, 'action': 'inbox', 'folder': 'Gone'})
        self.assertEqual(result['folders'][0]['name'], 'INBOX')
        client.uid.assert_not_called()

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_missing_selected_folder_refreshes_folder_list(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('NO', [b'no such folder'])
        client.list.return_value = ('OK', [b'() "/" INBOX'])
        result = mail.main({**self.req, 'action': 'inbox', 'folder': 'Gone'})
        self.assertEqual(result['messages'], [])
        self.assertEqual(result['folders'][0]['name'], 'INBOX')
        client.uid.assert_not_called()

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_failed_select_never_issues_uid(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('NO', [b'failure'])
        for action in ('search', 'read', 'attachment'):
            with self.subTest(action=action), tempfile.TemporaryDirectory() as directory:
                request = {**self.req, 'action': action, 'query': 'hello', 'uid': '1', 'index': 0, 'path': os.path.join(directory, 'file')}
                with self.assertRaisesRegex(RuntimeError, 'folder'):
                    mail.main(request)
                client.uid.assert_not_called()
