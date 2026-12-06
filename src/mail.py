import sys, json, ssl, imaplib, smtplib, email, re
import email.policy
from email.message import EmailMessage
from email.header import decode_header, make_header

def decoded(value):
    try:
        return str(make_header(decode_header(value or '')))
    except Exception:
        return str(value or '')

def find_trash(client):
    status, folders = client.list()
    if status != 'OK' or not folders:
        raise RuntimeError('Could not find the server trash folder')
    # Keep the server's quoted/encoded mailbox name intact for the IMAP command.
    pattern = re.compile(rb'^\(([^)]*)\)\s+(?:"(?:[^"\\]|\\.)*"|NIL)\s+("(?:[^"\\]|\\.)*"|[^\s]+)$', re.IGNORECASE)
    for entry in folders:
        if not isinstance(entry, bytes) or len(entry) > 2048:
            continue
        match = pattern.match(entry)
        flags = {flag.lower() for flag in match.group(1).split()} if match else set()
        if match and b'\\trash' in flags and b'\\noselect' not in flags:
            target = match.group(2)
            if target.lower() not in (b'inbox', b'"inbox"'):
                return target
    raise RuntimeError('The server did not identify a trash folder')


def require_ok(result, message):
    if result[0] != 'OK':
        raise RuntimeError(message)
    return result[1]


def main(req):
    sslctx = ssl.create_default_context()
    if req['action'] == 'inbox':
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            client.select('INBOX', readonly=True)
            typ, data = client.uid('search', None, 'ALL')
            if typ != 'OK' or not data: raise RuntimeError('IMAP search failed')
            recent = data[0].split()[-50:]
            typ, data = client.uid('search', None, 'UNSEEN')
            if typ != 'OK' or not data: raise RuntimeError('IMAP unread search failed')
            unseen = data[0].split()
            if any(not uid.isdigit() for uid in recent + unseen): raise RuntimeError('Invalid IMAP message ID')
            # Include older unread mail as well as recent mail, with a bound on
            # work for mailboxes containing very large numbers of unread items.
            unseen_set = set(unseen)
            selected = set(recent) | set(unseen[-200:])
            omitted = len(unseen_set - selected)
            messages = []
            ordered = sorted(selected, key=int, reverse=True)
            received = set()
            for offset in range(0, len(ordered), 50):
                batch = ordered[offset:offset + 50]
                typ, parts = client.uid('fetch', b','.join(batch), '(UID FLAGS BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)] RFC822.SIZE)')
                if typ != 'OK' or not parts:
                    continue
                for part in parts:
                    if not isinstance(part, tuple) or len(part) < 2 or not isinstance(part[0], bytes):
                        continue
                    uid_match = re.search(rb'\bUID\s+(\d+)\b', part[0], re.IGNORECASE)
                    if not uid_match:
                        continue
                    uid = uid_match.group(1)
                    if uid not in selected or uid in received:
                        continue
                    received.add(uid)
                    header = email.message_from_bytes(part[1])
                    flags = re.search(rb'\bFLAGS\s+\(([^)]*)\)', part[0], re.IGNORECASE)
                    unread = (not any(flag.lower() == b'\\seen' for flag in flags.group(1).split())) if flags else uid in unseen_set
                    messages.append({'uid': uid.decode('ascii'), 'from': decoded(header.get('From'))[:500], 'subject': decoded(header.get('Subject'))[:500], 'date': decoded(header.get('Date'))[:200], 'unread': unread})
            omitted += len((unseen_set & selected) - received)
            messages.sort(key=lambda message: int(message['uid']), reverse=True)
            return {'messages': messages, 'unreadOmitted': omitted}
    if req['action'] == 'read':
        uid = req['uid']
        if not uid.isascii() or not uid.isdigit(): raise ValueError('Invalid message ID')
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            client.select('INBOX', readonly=False)
            typ, size = client.uid('fetch', uid, '(RFC822.SIZE)')
            found = re.search(rb'RFC822.SIZE (\d+)', size[0] if size else b'')
            if typ != 'OK' or not found or int(found.group(1)) > 2_000_000: raise RuntimeError('Message is unavailable or larger than 2 MB')
            typ, data = client.uid('fetch', uid, '(BODY[])')
            if typ != 'OK' or not data or not isinstance(data[0], tuple): raise RuntimeError('Could not fetch message')
            msg = email.message_from_bytes(data[0][1], policy=email.policy.default)
            part = msg.get_body(preferencelist=('plain',)) if msg.is_multipart() else msg
            body = part.get_content() if part and part.get_content_type() == 'text/plain' else '[No plain text body]'
            return {'body': str(body)[:500000]}
    if req['action'] == 'delete':
        uid = req.get('uid', '')
        if not isinstance(uid, str) or not uid.isascii() or not uid.isdigit():
            raise ValueError('Invalid message ID')
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            trash = find_trash(client)
            require_ok(client.select('INBOX', readonly=False), 'Could not open inbox')
            data = require_ok(client.uid('fetch', uid, '(UID)'), 'Could not find message')
            if not data or not any(isinstance(item, bytes) and re.search(rb'\bUID\s+' + uid.encode() + rb'\b', item) for item in data):
                raise RuntimeError('Message is no longer in the inbox')
            if 'MOVE' in client.capabilities:
                require_ok(client.uid('move', uid, trash), 'Could not move message to trash')
            elif 'UIDPLUS' in client.capabilities:
                require_ok(client.uid('copy', uid, trash), 'Could not copy message to trash')
                require_ok(client.uid('store', uid, '+FLAGS.SILENT', r'(\Deleted)'), 'Copied to trash but could not remove from inbox')
                require_ok(client.uid('expunge', uid), 'Copied to trash but could not finish removing from inbox')
            else:
                raise RuntimeError('Server cannot safely move messages to trash')
            return {'deleted': True}
    if req['action'] == 'mark_all_read':
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            require_ok(client.select('INBOX', readonly=False), 'Could not open inbox')
            data = require_ok(client.uid('search', None, 'UNSEEN'), 'Could not find unread messages')
            ids = data[0].split() if data and data[0] else []
            if any(not uid.isdigit() for uid in ids):
                raise RuntimeError('Invalid IMAP message ID')
            for offset in range(0, len(ids), 200):
                require_ok(client.uid('store', b','.join(ids[offset:offset + 200]), '+FLAGS.SILENT', r'(\Seen)'), 'Could not mark every message as read; some may have changed')
            return {'marked': len(ids)}
    if req['action'] == 'send':
        msg = EmailMessage()
        msg['From'] = req['username']; msg['To'] = req['to']; msg['Subject'] = req['subject']
        msg.set_content(req['body'])
        port = int(req['smtpPort'])
        if port == 465:
            client = smtplib.SMTP_SSL(req['smtpHost'], port, timeout=20, context=sslctx)
        else:
            client = smtplib.SMTP(req['smtpHost'], port, timeout=20)
            client.ehlo(); client.starttls(context=sslctx); client.ehlo()
        with client:
            client.login(req['username'], req['password']); client.send_message(msg)
        return {'sent': True}
    raise ValueError('Unknown action')

if __name__ == '__main__':
    try:
        import email.policy
        request = json.load(sys.stdin)
        print(json.dumps({'ok': True, **main(request)}, ensure_ascii=False))
    except Exception as exc:
        print(json.dumps({'ok': False, 'error': str(exc), 'connection_error': isinstance(exc, (OSError, imaplib.IMAP4.abort, smtplib.SMTPServerDisconnected)) and not isinstance(exc, ssl.SSLCertVerificationError)}, ensure_ascii=False))
