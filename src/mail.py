import sys, json, ssl, imaplib, smtplib, email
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
            if typ != 'OK': raise RuntimeError('IMAP search failed')
            messages = []
            for uid in reversed(data[0].split()[-50:]):
                typ, parts = client.uid('fetch', uid, '(BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)] RFC822.SIZE)')
                if typ != 'OK' or not parts or not isinstance(parts[0], tuple): continue
                header = email.message_from_bytes(parts[0][1])
                messages.append({'uid': uid.decode('ascii'), 'from': decoded(header.get('From'))[:500], 'subject': decoded(header.get('Subject'))[:500], 'date': decoded(header.get('Date'))[:200]})
            return {'messages': messages}
    if req['action'] == 'read':
        uid = req['uid']
        if not uid.isascii() or not uid.isdigit(): raise ValueError('Invalid message ID')
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            client.select('INBOX', readonly=False)
            typ, size = client.uid('fetch', uid, '(RFC822.SIZE)')
            import re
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
