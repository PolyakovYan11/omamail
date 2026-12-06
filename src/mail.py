import sys, json, ssl, imaplib, smtplib, email, re
import email.policy
from email.message import EmailMessage
from email.header import decode_header, make_header

def decoded(value):
    try:
        return str(make_header(decode_header(value or '')))
    except Exception:
        return str(value or '')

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
