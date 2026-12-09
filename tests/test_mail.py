import base64
import importlib.util
import os
import tempfile
import unittest
from email.message import EmailMessage
from unittest.mock import MagicMock, patch
from pathlib import Path

spec = importlib.util.spec_from_file_location('mail', Path(__file__).parent.parent / 'src/mail.py')
mail = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mail)

class MailTest(unittest.TestCase):
    def setUp(self):
        self.req = {'username':'person@example.test', 'password':'secret', 'imapHost':'imap.example.test', 'imapPort':993, 'smtpHost':'smtp.example.test', 'smtpPort':587}

    @patch.object(mail.smtplib, 'SMTP_SSL')
    @patch.object(mail, 'save_sent_copy', return_value=(False, ''))
    def test_partial_delivery_reports_rejected_recipients(self, saved, smtp):
        smtp.return_value.send_message.return_value = {'bad@example.test': (550, b'no such user')}
        result = mail.main({**self.req, 'smtpPort': 465, 'action': 'send', 'to': 'ok@example.test, bad@example.test'})
        self.assertTrue(result['sent'])
        self.assertFalse(result['sentCopySaved'])
        self.assertEqual(result['rejectedRecipients'], ['bad@example.test'])
        smtp.return_value.send_message.assert_called_once()

    @patch.object(mail.smtplib, 'SMTP_SSL')
    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_missing_sent_folder_reports_unsaved_copy(self, imap, smtp):
        imap.return_value.__enter__.return_value.list.return_value = ('OK', [b'(\\HasNoChildren) "/" INBOX'])
        smtp.return_value.send_message.return_value = {}
        result = mail.main({**self.req, 'smtpPort': 465, 'action': 'send', 'to': 'ok@example.test'})
        self.assertTrue(result['sent'])
        self.assertFalse(result['sentCopySaved'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_unflagged_trash_is_identified_and_changed_trash_stops_deletion(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.list.return_value = ('OK', [b'(\\HasNoChildren) "/" "Trash"'])
        self.assertEqual(mail.list_folders(client)[0]['special'], 'trash')
        client.select.return_value = ('OK', [b'1'])
        client.uid.return_value = ('OK', [b'1 (UID 42)'])
        client.capabilities = ('UIDPLUS',)
        with self.assertRaisesRegex(RuntimeError, 'trash folder changed'):
            mail.main({**self.req, 'action': 'delete', 'uid': '42', 'folder': '"Trash"', 'expectedPermanent': False})
        self.assertEqual([call.args[0] for call in client.uid.call_args_list], ['fetch'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_eml_attachment_can_be_read_and_saved(self, factory):
        original = EmailMessage(); original['Subject'] = 'Inside'; original.set_content('message body')
        original.add_attachment(b'nested', maintype='text', subtype='plain', filename='nested.txt')
        outer = EmailMessage(); outer.set_content('outer body'); outer.add_attachment(original, filename='original.eml')
        raw = outer.as_bytes()
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 1000)']), ('OK', [(b'body', raw)])] * 2
        details = mail.main({**self.req, 'action': 'read', 'uid': '1'})
        self.assertEqual([a['filename'] for a in details['attachments']], ['original.eml'])
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, 'original.eml')
            mail.main({**self.req, 'action': 'attachment', 'uid': '1', 'index': 0, 'path': path})
            with open(path, 'rb') as saved:
                self.assertIn(b'Subject: Inside', saved.read())

    @patch.object(mail, 'save_sent_copy', return_value=(True, ''))
    @patch.object(mail.smtplib, 'SMTP_SSL')
    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_forward_includes_original_attachment_before_sending(self, factory, smtp, saved):
        original = EmailMessage(); original.set_content('body')
        original.add_attachment(b'file contents', maintype='application', subtype='octet-stream', filename='report.bin')
        nested = EmailMessage(); nested['Subject'] = 'Embedded'; nested.set_content('inside')
        original.add_attachment(nested, filename='original.eml')
        raw = original.as_bytes()
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 1000)']), ('OK', [(b'body', raw)])]
        result = mail.main({**self.req, 'smtpPort': 465, 'action': 'send', 'to': 'other@example.test',
                            'forwardAttachments': {'uid': '42', 'folder': 'INBOX', 'indices': [0, 1]}})
        self.assertTrue(result['sent'])
        sent = smtp.return_value.send_message.call_args.args[0]
        attachments = list(sent.iter_attachments())
        self.assertEqual(attachments[0].get_filename(), 'report.bin')
        self.assertEqual(attachments[0].get_payload(decode=True), b'file contents')
        self.assertEqual(attachments[1].get_filename(), 'original.eml')
        self.assertEqual(attachments[1].get_payload(0)['Subject'], 'Embedded')
        self.assertEqual(client.uid.call_args.args[2], '(BODY.PEEK[])')

    @patch.object(mail.smtplib, 'SMTP_SSL')
    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_forward_does_not_send_when_original_is_missing(self, factory, smtp):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.select.return_value = ('OK', [b'0'])
        client.uid.return_value = ('OK', [])
        with self.assertRaisesRegex(RuntimeError, 'Original message'):
            mail.main({**self.req, 'smtpPort': 465, 'action': 'send', 'to': 'other@example.test',
                       'forwardAttachments': {'uid': '42', 'folder': 'INBOX', 'indices': [0]}})
        smtp.assert_not_called()

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_inbox_uses_read_only_and_peek(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'12']), ('OK', [b'12']), ('OK', [(b'1 (UID 12 FLAGS ()', b'From: sender@example.test\r\nSubject: Hello\r\n\r\n')])]
        result = mail.main({**self.req, 'action':'inbox'})
        client.select.assert_called_once_with('INBOX', readonly=True)
        self.assertIn('BODY.PEEK', client.uid.call_args.args[2])
        self.assertEqual(result['messages'][0]['subject'], 'Hello')
        self.assertTrue(result['messages'][0]['unread'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_old_unread_is_included_and_flags_are_authoritative(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        def reply(command, *args):
            if command == 'search':
                return ('OK', [b' '.join(str(i).encode() for i in range(1, 61))] if args[-1] == 'ALL' else [b'1 60'])
            parts = []
            for uid in args[0].split(b','):
                flags = b'FLAGS ()' if uid == b'1' else b'FLAGS (\\Seen)'
                parts.append((b'1 (UID ' + uid + b' ' + flags, b'From: test@example.test\r\nSubject: Hi\r\n\r\n'))
                parts.append(b')')
            return 'OK', parts
        client.uid.side_effect = reply
        result = mail.main({**self.req, 'action': 'inbox'})
        self.assertEqual(len(result['messages']), 51)
        self.assertEqual(result['messages'][-1]['uid'], '1')
        self.assertTrue(result['messages'][-1]['unread'])
        self.assertFalse(result['messages'][0]['unread'])
        self.assertEqual(result['unreadOmitted'], 0)
        self.assertEqual(sum(call.args[0] == 'fetch' for call in client.uid.call_args_list), 2)

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_html_only_message_is_read_as_text(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        html = '<html><head><style>p{color:red}</style><title>skip me</title></head><body><h1>Hello</h1><p>World &amp; <b>friends</b></p><script>evil()</script><ul><li>one</li><li>two</li></ul></body></html>'
        raw = ('From: sender@example.test\r\nSubject: html\r\nContent-Type: text/html; charset=utf-8\r\nContent-Transfer-Encoding: 8bit\r\n\r\n' + html).encode('utf-8')
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 400)']), ('OK', [(b'body', raw)])]
        body = mail.main({**self.req, 'action': 'read', 'uid': '1'})['body']
        self.assertIn('Hello', body)
        self.assertIn('World & friends', body)
        self.assertIn('- one', body)
        self.assertNotIn('evil', body)
        self.assertNotIn('skip me', body)
        self.assertNotIn('<', body)

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_multipart_alternative_prefers_plain_text(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        raw = (b'From: sender@example.test\r\nSubject: both\r\nMIME-Version: 1.0\r\n'
               b'Content-Type: multipart/alternative; boundary="b"\r\n\r\n'
               b'--b\r\nContent-Type: text/plain; charset=cp1251\r\nContent-Transfer-Encoding: base64\r\n\r\n'
               + base64.b64encode('Привет'.encode('cp1251')) + b'\r\n'
               b'--b\r\nContent-Type: text/html; charset=utf-8\r\n\r\n<p>HTML</p>\r\n--b--\r\n')
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 400)']), ('OK', [(b'body', raw)])]
        body = mail.main({**self.req, 'action': 'read', 'uid': '1'})['body']
        self.assertEqual(body, 'Привет')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_html_alternative_is_used_when_plain_is_missing(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        raw = (b'From: sender@example.test\r\nSubject: html\r\nMIME-Version: 1.0\r\n'
               b'Content-Type: multipart/alternative; boundary="b"\r\n\r\n'
               b'--b\r\nContent-Type: text/html; charset=x-unknown\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\n'
               b'<p>Hello=20again</p>\r\n--b--\r\n')
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 400)']), ('OK', [(b'body', raw)])]
        body = mail.main({**self.req, 'action': 'read', 'uid': '1'})['body']
        self.assertEqual(body, 'Hello again')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_opening_message_marks_it_read(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 50)']), ('OK', [(b'body', b'Content-Type: text/plain\r\n\r\nhello')])]
        result = mail.main({**self.req, 'action': 'read', 'uid': '1'})
        client.select.assert_called_once_with('INBOX', readonly=False)
        self.assertEqual(client.uid.call_args.args[2], '(BODY[])')
        self.assertEqual(result['body'], 'hello')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_move_selected_message_to_server_trash(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.list.return_value = ('OK', [b'(\\Trash) "/" "[Gmail]/Trash"'])
        client.select.return_value = ('OK', [b'10'])
        client.capabilities = ('MOVE', 'UIDPLUS')
        client.uid.side_effect = [('OK', [b'1 (UID 42)']), ('OK', [b'moved'])]
        self.assertTrue(mail.main({**self.req, 'action':'delete', 'uid':'42'})['deleted'])
        client.uid.assert_any_call('move', '42', b'"[Gmail]/Trash"')
        self.assertFalse(any(c.args[0] == 'expunge' for c in client.uid.call_args_list))

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_uidplus_fallback_expunge_is_limited_to_selected_uid(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.list.return_value = ('OK', [b'(\\Trash) "/" Trash'])
        client.select.return_value = ('OK', [b'10'])
        client.capabilities = ('UIDPLUS',)
        client.uid.side_effect = [('OK', [b'1 (UID 42)'])] + [('OK', [b'ok'])] * 3
        self.assertTrue(mail.main({**self.req, 'action':'delete', 'uid':'42'})['deleted'])
        client.uid.assert_any_call('copy', '42', b'Trash')
        client.uid.assert_any_call('store', '42', '+FLAGS.SILENT', r'(\Deleted)')
        client.uid.assert_any_call('expunge', '42')
        self.assertEqual([call.args[0] for call in client.uid.call_args_list], ['fetch', 'copy', 'store', 'expunge'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_no_trash_or_safe_move_does_not_mutate(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.list.return_value = ('OK', [b'(\\Inbox) "/" INBOX'])
        with self.assertRaises(RuntimeError):
            mail.main({**self.req, 'action':'delete', 'uid':'42'})
        client.uid.assert_not_called()
        client.list.return_value = ('OK', [b'(\\Trash) "/" Trash'])
        client.select.return_value = ('OK', [b'10'])
        client.uid.return_value = ('OK', [b'1 (UID 42)'])
        client.capabilities = ()
        with self.assertRaises(RuntimeError):
            mail.main({**self.req, 'action':'delete', 'uid':'42'})
        self.assertTrue(all(call.args[0] == 'fetch' for call in client.uid.call_args_list))

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_mark_all_reads_every_unseen_uid_on_server(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.select.return_value = ('OK', [b'300'])
        ids = b' '.join(str(i).encode() for i in range(1, 252))
        client.uid.side_effect = [('OK', [ids]), ('OK', [b'ok']), ('OK', [b'ok'])]
        result = mail.main({**self.req, 'action':'mark_all_read'})
        self.assertEqual(result['marked'], 251)
        stores = [call for call in client.uid.call_args_list if call.args[0] == 'store']
        self.assertEqual(len(stores), 2)
        self.assertEqual(sum(len(call.args[1].split(b',')) for call in stores), 251)
        self.assertTrue(all(call.args[2:] == ('+FLAGS.SILENT', r'(\Seen)') for call in stores))

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_partial_mark_failure_is_reported(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.select.return_value = ('OK', [b'300'])
        ids = b' '.join(str(i).encode() for i in range(1, 252))
        client.uid.side_effect = [('OK', [ids]), ('OK', [b'ok']), ('NO', [b'failed'])]
        with self.assertRaisesRegex(RuntimeError, 'some may have changed'):
            mail.main({**self.req, 'action':'mark_all_read'})

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    @patch.object(mail.smtplib, 'SMTP')
    def test_send_requires_starttls_before_login(self, factory, imap_factory):
        client = factory.return_value
        imap_factory.return_value.__enter__.return_value.list.return_value = ('OK', [])
        self.assertTrue(mail.main({**self.req, 'action':'send', 'to':'other@example.test', 'subject':'Hello', 'body':'Hi'})['sent'])
        names = [call[0] for call in client.method_calls]
        self.assertLess(names.index('starttls'), names.index('login'))
        client.send_message.assert_called_once()

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_folders_are_decoded_and_sorted(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.list.return_value = ('OK', [
            b'(\\HasNoChildren \\Trash) "/" "&BCMENAQwBDsEUQQ9BD0ESwQ1-"',
            b'(\\HasNoChildren) "/" "My Folder"',
            b'(\\Noselect \\HasChildren) "/" "[Gmail]"',
            b'(\\HasNoChildren \\Sent) "/" "&BB4EQgQ,BEAEMAQyBDsENQQ9BD0ESwQ1-"',
            b'(\\HasNoChildren) "/" INBOX',
        ])
        folders = mail.main({**self.req, 'action':'folders'})['folders']
        self.assertEqual([folder['label'] for folder in folders], ['INBOX', 'Отправленные', 'Удалённые', 'My Folder'])
        self.assertEqual([folder['special'] for folder in folders], ['inbox', 'sent', 'trash', ''])
        # The token keeps the quotes LIST wrote, so it can go back in a command.
        self.assertEqual(folders[3]['name'], '"My Folder"')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_inbox_reads_the_requested_folder(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'']), ('OK', [b''])]
        client.list.return_value = ('OK', [b'(\\HasNoChildren \\Sent) "/" "Sent Items"'])
        result = mail.main({**self.req, 'action':'inbox', 'folder':'"Sent Items"'})
        client.select.assert_called_once_with('"Sent Items"', readonly=True)
        self.assertEqual(result['messages'], [])
        self.assertEqual(result['folders'][0]['label'], 'Sent Items')

    def test_folder_name_with_control_characters_is_rejected(self):
        with self.assertRaises(ValueError):
            mail.main({**self.req, 'action':'inbox', 'folder':'INBOX\r\nA2 DELETE INBOX'})

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_delete_in_trash_is_permanent(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.list.return_value = ('OK', [b'(\\HasNoChildren \\Trash) "/" Trash', b'(\\HasNoChildren) "/" INBOX'])
        client.select.return_value = ('OK', [b'10'])
        client.capabilities = ('MOVE', 'UIDPLUS')
        client.uid.side_effect = [('OK', [b'1 (UID 42)']), ('OK', [b'ok']), ('OK', [b'ok'])]
        result = mail.main({**self.req, 'action':'delete', 'uid':'42', 'folder':'Trash'})
        self.assertTrue(result['deleted'])
        self.assertTrue(result['permanent'])
        self.assertEqual([call.args[0] for call in client.uid.call_args_list], ['fetch', 'store', 'expunge'])
        client.uid.assert_any_call('expunge', '42')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_sent_copy_is_appended_to_the_sent_folder(self, smtp_factory, imap_factory):
        imap_client = imap_factory.return_value.__enter__.return_value
        imap_client.list.return_value = ('OK', [b'(\\HasNoChildren \\Sent) "/" Sent'])
        imap_client.append.return_value = ('OK', [b'ok'])
        result = mail.main({**self.req, 'smtpPort':465, 'action':'send', 'to':'other@example.test', 'subject':'Hello', 'body':'Hi'})
        self.assertTrue(result['sent'])
        self.assertTrue(result['sentCopySaved'])
        imap_client.append.assert_called_once()
        args = imap_client.append.call_args.args
        self.assertEqual(args[0], 'Sent')
        self.assertEqual(args[1], r'(\Seen)')
        self.assertIn(b'Subject: Hello', args[3])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_send_stays_sent_when_the_copy_fails(self, smtp_factory, imap_factory):
        imap_factory.return_value.__enter__.return_value.login.side_effect = OSError('imap down')
        result = mail.main({**self.req, 'smtpPort':465, 'action':'send', 'to':'other@example.test', 'subject':'Hello', 'body':'Hi'})
        self.assertTrue(result['sent'])
        self.assertFalse(result['sentCopySaved'])
        self.assertIn('imap down', result['sentCopyError'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_sent_copy_list_failure_is_reported(self, smtp_factory, imap_factory):
        imap_client = imap_factory.return_value.__enter__.return_value
        imap_client.list.return_value = ('NO', [b'failure'])
        result = mail.main({**self.req, 'smtpPort':465, 'action':'send', 'to':'other@example.test', 'subject':'Hello', 'body':'Hi'})
        self.assertTrue(result['sent'])
        self.assertFalse(result['sentCopySaved'])
        self.assertIn('Could not list', result['sentCopyError'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_sent_copy_falls_back_to_a_conventional_sent_name(self, smtp_factory, imap_factory):
        imap_client = imap_factory.return_value.__enter__.return_value
        imap_client.list.return_value = ('OK', [b'(\\HasNoChildren) "/" Sent'])
        imap_client.append.return_value = ('OK', [b'ok'])
        result = mail.main({**self.req, 'smtpPort':465, 'action':'send', 'to':'other@example.test', 'subject':'Hello', 'body':'Hi'})
        self.assertTrue(result['sentCopySaved'])
        self.assertEqual(imap_client.append.call_args.args[0], 'Sent')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_search_uses_utf8_and_fetches_summaries(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [
            ('OK', [b'5 6']),
            ('OK', [(b'7 (UID 6 FLAGS (\\Seen))', b'From: sender@example.test\r\nSubject: Found\r\n\r\n')]),
            ('OK', []),
        ]
        result = mail.main({**self.req, 'action': 'search', 'query': 'Hello'})
        self.assertEqual(client.uid.call_args_list[0].args, ('search', 'CHARSET', 'UTF-8', 'TEXT', '"Hello"'))
        self.assertEqual(result['search'], 'Hello')
        self.assertEqual([message['subject'] for message in result['messages']], ['Found'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_search_sends_non_ascii_as_a_literal(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'']), ('OK', [])]
        result = mail.main({**self.req, 'action': 'search', 'query': 'Привет'})
        self.assertEqual(client.uid.call_args_list[0].args, ('search', 'CHARSET', 'UTF-8', 'TEXT'))
        self.assertEqual(client.literal, 'Привет'.encode('utf-8'))
        self.assertEqual(result['search'], 'Привет')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_flag_updates_the_server(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'ok'])]
        result = mail.main({**self.req, 'action': 'flag', 'uid': '42', 'flag': 'flagged', 'value': True})
        client.uid.assert_called_once_with('store', '42', '+FLAGS.SILENT', r'(\Flagged)')
        self.assertEqual(result, {'flag': 'flagged', 'value': True})
        client.uid.side_effect = [('OK', [b'ok'])]
        mail.main({**self.req, 'action': 'flag', 'uid': '42', 'flag': 'seen', 'value': False})
        client.uid.assert_called_with('store', '42', '-FLAGS.SILENT', r'(\Seen)')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_move_uses_the_target_token(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.capabilities = ('MOVE', 'UIDPLUS')
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'1 (UID 42)']), ('OK', [b'ok'])]
        result = mail.main({**self.req, 'action': 'move', 'uid': '42', 'target': '"Sent Items"'})
        client.uid.assert_any_call('move', '42', '"Sent Items"')
        self.assertTrue(result['moved'])
        with self.assertRaisesRegex(RuntimeError, 'already in that folder'):
            mail.main({**self.req, 'action': 'move', 'uid': '42', 'target': 'INBOX', 'folder': 'INBOX'})

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_attachment_is_saved_to_disk(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        raw = (b'From: sender@example.test\r\nSubject: files\r\nMIME-Version: 1.0\r\n'
               b'Content-Type: multipart/mixed; boundary="b"\r\n\r\n'
               b'--b\r\nContent-Type: text/plain\r\n\r\nhello\r\n'
               b'--b\r\nContent-Type: application/pdf; name="report.pdf"\r\nContent-Disposition: attachment; filename="report.pdf"\r\n'
               b'Content-Transfer-Encoding: base64\r\n\r\n' + base64.b64encode(b'%PDF-1.4 test') + b'\r\n--b--\r\n')
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 5000)']), ('OK', [(b'body', raw)])]
        with tempfile.TemporaryDirectory() as directory:
            target = os.path.join(directory, 'report.pdf')
            result = mail.main({**self.req, 'action': 'attachment', 'uid': '42', 'index': 0, 'path': target})
            self.assertTrue(result['saved'])
            self.assertEqual(result['filename'], 'report.pdf')
            with open(target, 'rb') as handle:
                self.assertEqual(handle.read(), b'%PDF-1.4 test')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_attachment_refuses_an_oversized_message_before_download(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 41000000)'])]
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(RuntimeError, 'too large'):
                mail.main({**self.req, 'action': 'attachment', 'uid': '42', 'index': 0,
                           'path': os.path.join(directory, 'report.pdf')})
        self.assertEqual([call.args[0] for call in client.uid.call_args_list], ['fetch'])

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_attachment_from_a_message_over_the_old_two_megabyte_limit(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        raw = (b'From: sender@example.test\r\nSubject: big\r\nMIME-Version: 1.0\r\n'
               b'Content-Type: multipart/mixed; boundary="b"\r\n\r\n'
               b'--b\r\nContent-Type: text/plain\r\n\r\nhello\r\n'
               b'--b\r\nContent-Type: application/pdf; name="report.pdf"\r\n'
               b'Content-Disposition: attachment; filename="report.pdf"\r\n'
               b'Content-Transfer-Encoding: base64\r\n\r\n' + base64.b64encode(b'%PDF-1.4 test') + b'\r\n--b--\r\n')
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 3000000)']), ('OK', [(b'body', raw)])]
        with tempfile.TemporaryDirectory() as directory:
            target = os.path.join(directory, 'report.pdf')
            result = mail.main({**self.req, 'action': 'attachment', 'uid': '42', 'index': 0, 'path': target})
            self.assertTrue(result['saved'])
            with open(target, 'rb') as handle:
                self.assertEqual(handle.read(), b'%PDF-1.4 test')

    def test_attachment_name_respects_the_filesystem_byte_limit(self):
        name = mail.utf8_name_limit('Ж' * 255 + '.pdf')
        self.assertLessEqual(len(name.encode('utf-8')), 255)
        self.assertTrue(name.endswith('.pdf'))

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_read_accepts_a_three_megabyte_message(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        raw = (b'From: sender@example.test\r\nSubject: big\r\nMIME-Version: 1.0\r\n'
               b'Content-Type: multipart/mixed; boundary="b"\r\n\r\n'
               b'--b\r\nContent-Type: text/plain\r\n\r\nhello\r\n'
               b'--b\r\nContent-Type: text/plain; name="note.txt"\r\n'
               b'Content-Disposition: attachment; filename="note.txt"\r\n\r\ntext\r\n--b--\r\n')
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 3000000)']), ('OK', [(b'body', raw)])]
        details = mail.main({**self.req, 'action': 'read', 'uid': '42'})
        self.assertEqual(details['body'], 'hello')
        self.assertEqual(details['attachments'][0]['filename'], 'note.txt')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_fetch_failure_is_reported(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.uid.side_effect = [('OK', [b'12']), ('OK', [b'12']), ('NO', [b'temporary failure'])]
        with self.assertRaisesRegex(RuntimeError, 'message list'):
            mail.main({**self.req, 'action': 'inbox'})
        client.uid.side_effect = [('OK', [b'5']), ('NO', [b'temporary failure'])]
        with self.assertRaisesRegex(RuntimeError, 'message list'):
            mail.main({**self.req, 'action': 'search', 'query': 'hello'})

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_delete_falls_back_to_a_conventional_trash_name(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        client.list.return_value = ('OK', [b'(\\HasNoChildren) "/" "Trash"', b'(\\HasNoChildren) "/" INBOX'])
        client.select.return_value = ('OK', [b'10'])
        client.capabilities = ('MOVE', 'UIDPLUS')
        client.uid.side_effect = [('OK', [b'1 (UID 42)']), ('OK', [b'ok'])]
        self.assertTrue(mail.main({**self.req, 'action': 'delete', 'uid': '42'})['deleted'])
        client.uid.assert_any_call('move', '42', b'"Trash"')

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    @patch.object(mail.smtplib, 'SMTP_SSL')
    def test_send_sets_reply_headers_and_attachments(self, smtp_factory, imap_factory):
        imap_client = imap_factory.return_value.__enter__.return_value
        imap_client.list.return_value = ('OK', [b'(\\Sent) "/" Sent'])
        imap_client.append.return_value = ('OK', [b'ok'])
        with tempfile.NamedTemporaryFile('wb', suffix='.txt', delete=False) as handle:
            handle.write(b'attachment body')
            path = handle.name
        self.addCleanup(os.unlink, path)
        result = mail.main({**self.req, 'smtpPort': 465, 'action': 'send', 'to': 'to@example.test',
                            'cc': 'cc@example.test', 'bcc': 'bcc@example.test', 'subject': 'Re: Hello',
                            'body': 'answer', 'inReplyTo': '<id@example.test>', 'references': '<root@example.test> <id@example.test>',
                            'attachments': [path]})
        self.assertTrue(result['sent'])
        raw = imap_client.append.call_args.args[3]
        self.assertIn(b'Cc: cc@example.test', raw)
        self.assertIn(b'In-Reply-To: <id@example.test>', raw)
        self.assertIn(b'References: <root@example.test> <id@example.test>', raw)
        self.assertIn(b'filename="', raw)
        self.assertNotIn(b'Bcc:', raw)

    @patch.object(mail.imaplib, 'IMAP4_SSL')
    def test_read_returns_reply_details_and_attachments(self, factory):
        client = factory.return_value.__enter__.return_value
        client.select.return_value = ('OK', [b'1'])
        raw = (b'From: "Sender Name" <sender@example.test>\r\nTo: me@example.test\r\nCc: copy@example.test\r\n'
               b'Subject: Details\r\nDate: Mon, 1 Jan 2026 10:00:00 +0300\r\nMessage-ID: <id@example.test>\r\n'
               b'References: <root@example.test>\r\nMIME-Version: 1.0\r\nContent-Type: multipart/mixed; boundary="b"\r\n\r\n'
               b'--b\r\nContent-Type: text/plain\r\n\r\nbody\r\n'
               b'--b\r\nContent-Type: text/plain; name="note.txt"\r\nContent-Disposition: attachment; filename="note.txt"\r\n\r\ntext\r\n--b--\r\n')
        client.uid.side_effect = [('OK', [b'1 (RFC822.SIZE 500)']), ('OK', [(b'body', raw)])]
        details = mail.main({**self.req, 'action': 'read', 'uid': '42'})
        self.assertEqual(details['fromAddress'], 'sender@example.test')
        self.assertEqual(details['to'], ['me@example.test'])
        self.assertEqual(details['cc'], ['copy@example.test'])
        self.assertEqual(details['messageId'], '<id@example.test>')
        self.assertEqual(details['references'], '<root@example.test>')
        self.assertEqual(details['attachments'][0]['filename'], 'note.txt')
        self.assertEqual(details['body'], 'body')

    def test_rejects_bad_uid_before_network(self):
        with self.assertRaises(ValueError):
            mail.main({**self.req, 'action':'read', 'uid':'1:5'})

if __name__ == '__main__': unittest.main()
