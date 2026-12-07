import sys, json, ssl, imaplib, smtplib, email, re, base64, time, os, mimetypes
import email.policy, email.utils
from email.message import EmailMessage
from email.header import decode_header, make_header
from html.parser import HTMLParser

# A 25 MB attachment becomes ~34 MB of base64 plus headers, so cap the whole
# message before downloading it. The cap also bounds parser memory.
MAX_MESSAGE_BYTES = 40_000_000
MAX_ATTACHMENT_BYTES = 25_000_000
SENT_FALLBACK_NAMES = {'sent', 'sent items', 'sent messages', 'отправленные', 'отправлено', 'исходящие'}
TRASH_FALLBACK_NAMES = {'trash', 'trash bin', 'deleted items', 'deleted messages', 'корзина', 'удалённые', 'удаленные'}

def decoded(value):
    try:
        return str(make_header(decode_header(value or '')))
    except Exception:
        return str(value or '')


# Plain-text rendering for mail that only ships HTML: most newsletters are a
# single text/html part, and the reader has no HTML engine.
class HTMLText(HTMLParser):
    BLOCK = {'address', 'article', 'aside', 'blockquote', 'div', 'dl', 'dt', 'dd', 'fieldset', 'figcaption',
             'figure', 'footer', 'form', 'h1', 'h2', 'h3', 'h4', 'h5', 'h6', 'header', 'hr', 'li', 'main',
             'nav', 'ol', 'p', 'pre', 'section', 'table', 'tbody', 'thead', 'tfoot', 'tr', 'ul'}
    SKIP = {'script', 'style', 'head', 'title'}

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.parts = []
        self.skipping = 0

    def handle_starttag(self, tag, attrs):
        if tag in self.SKIP:
            self.skipping += 1
        elif tag == 'br':
            self.parts.append('\n')
        elif tag == 'li':
            self.parts.append('\n- ')
        elif tag in ('td', 'th'):
            self.parts.append('  ')
        elif tag in self.BLOCK:
            self.parts.append('\n')

    def handle_startendtag(self, tag, attrs):
        if tag == 'br':
            self.parts.append('\n')
        elif tag in self.BLOCK:
            self.parts.append('\n')

    def handle_endtag(self, tag):
        if tag in self.SKIP:
            self.skipping = max(0, self.skipping - 1)
        elif tag in self.BLOCK and tag not in ('br', 'hr'):
            self.parts.append('\n')

    def handle_data(self, data):
        if not self.skipping:
            self.parts.append(data)


def html_to_text(markup):
    parser = HTMLText()
    try:
        parser.feed(markup)
        parser.close()
    except Exception:
        return re.sub(r'<[^>]+>', ' ', markup)
    lines = []
    for line in ''.join(parser.parts).replace('\r\n', '\n').replace('\xa0', ' ').split('\n'):
        lines.append(re.sub(r'[ \t]+', ' ', line).strip())
    return re.sub(r'\n{3,}', '\n\n', '\n'.join(lines)).strip()


def part_text(part):
    payload = part.get_payload(decode=True)
    if payload is None:
        value = part.get_payload()
        if not isinstance(value, str):
            return ''
        payload = value.encode('utf-8', 'replace')
    charset = (part.get_content_charset() or 'utf-8').lower()
    try:
        return payload.decode(charset, 'replace')
    except LookupError:
        return payload.decode('utf-8', 'replace')


def message_text(msg):
    plain = msg.get_body(preferencelist=('plain',))
    plain_text = part_text(plain) if plain is not None else ''
    if plain_text.strip():
        return plain_text
    html = msg.get_body(preferencelist=('html',))
    if html is not None:
        return html_to_text(part_text(html))
    return plain_text


def address_list(value):
    try:
        return [address for name, address in email.utils.getaddresses([value or '']) if address]
    except Exception:
        return []


# The leaf parts a reader can save: anything with a filename or an explicit
# attachment disposition, in the same order every time.
def attachment_parts(msg):
    parts = []
    def visit(part):
        if part.get_filename() or part.get_content_disposition() == 'attachment':
            parts.append(part)
        elif part.is_multipart():
            for child in part.iter_parts():
                visit(child)
    visit(msg)
    return parts


def attachment_payload(part):
    payload = part.get_payload(decode=True)
    if payload is not None:
        return payload
    if part.get_content_type() == 'message/rfc822' and part.is_multipart():
        return b'\r\n'.join(item.as_bytes(policy=email.policy.SMTP) for item in part.get_payload())
    raise RuntimeError('Unsupported attachment format')


def add_attachment(msg, payload, content_type, filename):
    maintype, subtype = content_type.split('/', 1)
    if content_type == 'message/rfc822':
        nested = email.message_from_bytes(payload, policy=email.policy.default)
        msg.add_attachment(nested, subtype='rfc822', filename=filename)
    else:
        msg.add_attachment(payload, maintype=maintype, subtype=subtype, filename=filename)


def utf8_name_limit(name, limit=255):
    # File systems limit a name component in bytes, not characters. Keep the
    # extension and cut the stem on a character boundary.
    if len(name.encode('utf-8')) <= limit:
        return name
    stem, extension = os.path.splitext(name)
    extension_bytes = extension.encode('utf-8')
    if len(extension_bytes) > 32:
        extension = extension_bytes[:32].decode('utf-8', 'ignore')
        extension_bytes = extension.encode('utf-8')
    budget = limit - len(extension_bytes)
    if budget < 1:
        return extension_bytes[:limit].decode('utf-8', 'ignore') or 'attachment'
    return stem.encode('utf-8')[:budget].decode('utf-8', 'ignore') + extension


def attachment_name(part, index):
    name = decoded(part.get_filename() or '').strip()
    if not name:
        extension = mimetypes.guess_extension(part.get_content_type()) or '.bin'
        name = f'attachment-{index + 1}{extension}'
    name = os.path.basename(name.replace('\\', '/'))
    name = utf8_name_limit(name)
    return name or f'attachment-{index + 1}.bin'


def fetch_summaries(client, ordered, unseen_set):
    messages = []
    received = set()
    for offset in range(0, len(ordered), 50):
        batch = ordered[offset:offset + 50]
        batch_set = set(batch)
        typ, parts = client.uid('fetch', b','.join(batch), '(UID FLAGS BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)] RFC822.SIZE)')
        if typ != 'OK':
            raise RuntimeError('Could not fetch the message list')
        if not parts:
            continue
        for part in parts:
            if not isinstance(part, tuple) or len(part) < 2 or not isinstance(part[0], bytes):
                continue
            uid_match = re.search(rb'\bUID\s+(\d+)\b', part[0], re.IGNORECASE)
            if not uid_match:
                continue
            uid = uid_match.group(1)
            if uid not in batch_set or uid in received:
                continue
            received.add(uid)
            header = email.message_from_bytes(part[1])
            flags = re.search(rb'\bFLAGS\s+\(([^)]*)\)', part[0], re.IGNORECASE)
            flag_set = {flag.lower() for flag in flags.group(1).split()} if flags else set()
            unread = (b'\\seen' not in flag_set) if flags else uid in unseen_set
            flagged = b'\\flagged' in flag_set
            messages.append({'uid': uid.decode('ascii'), 'from': decoded(header.get('From'))[:500],
                             'subject': decoded(header.get('Subject'))[:500], 'date': decoded(header.get('Date'))[:200],
                             'unread': unread, 'flagged': flagged})
    messages.sort(key=lambda message: int(message['uid']), reverse=True)
    return messages, received


# RFC 3501 section 5.1.3: mailbox names travel in a modified UTF-7 so that
# any Unicode name fits an IMAP atom.
def decode_utf7(value):
    result = []
    index = 0
    while index < len(value):
        char = value[index]
        if char != '&':
            result.append(char)
            index += 1
            continue
        end = value.find('-', index + 1)
        if end < 0:
            result.append('&')
            index += 1
            continue
        chunk = value[index + 1:end]
        if not chunk:
            result.append('&')
        else:
            try:
                encoded = chunk.replace(',', '/')
                encoded += '=' * (-len(encoded) % 4)
                result.append(base64.b64decode(encoded, validate=True).decode('utf-16-be'))
            except Exception:
                result.append(value[index:end + 1])
        index = end + 1
    return ''.join(result)


def unquote(token):
    if len(token) >= 2 and token.startswith('"') and token.endswith('"'):
        return re.sub(r'\\(.)', r'\1', token[1:-1])
    return token


# A LIST response: flags, delimiter (quoted or NIL), mailbox (quoted or atom).
# Keep the mailbox exactly as the server wrote it, quotes included, so the
# same text can go back in a command.
PATTERN = re.compile(rb'^\(([^)]*)\)\s+(?:"(?:[^"\\]|\\.)*"|NIL)\s+("(?:[^"\\]|\\.)*"|[^\s]+)$', re.IGNORECASE)
SPECIAL_USE = ((b'\\sent', 'sent'), (b'\\drafts', 'drafts'), (b'\\junk', 'junk'), (b'\\trash', 'trash'),
               (b'\\archive', 'archive'), (b'\\flagged', 'flagged'), (b'\\all', 'all'))
FOLDER_ORDER = {'inbox': 0, 'sent': 1, 'drafts': 2, 'junk': 3, 'trash': 4, 'archive': 5, 'all': 6}


def list_folders(client):
    status, entries = client.list()
    if status != 'OK' or not entries:
        return []
    trash = trash_from_entries(entries)
    folders = []
    seen = set()
    for entry in entries:
        if not isinstance(entry, bytes) or len(entry) > 2048:
            continue
        match = PATTERN.match(entry)
        if not match:
            continue
        flags = {flag.lower() for flag in match.group(1).split()}
        if b'\\noselect' in flags:
            continue
        try:
            token = match.group(2).decode('ascii')
        except UnicodeDecodeError:
            token = match.group(2).decode('utf-8', 'replace')
        name = unquote(token)
        if not name or name in seen:
            continue
        seen.add(name)
        special = 'inbox' if name.upper() == 'INBOX' else ''
        for flag, kind in SPECIAL_USE:
            if flag in flags and kind != 'trash':
                special = special or kind
                break
        if trash and unquote(token).casefold() == unquote(trash.decode('ascii', 'replace')).casefold():
            special = 'trash'
        folders.append({'name': token, 'label': decode_utf7(name), 'special': special})
    folders.sort(key=lambda folder: (FOLDER_ORDER.get(folder['special'], 7), folder['label'].casefold()))
    return folders


def trash_from_entries(folders):
    # Keep the server's quoted/encoded mailbox name intact for the IMAP command.
    for entry in folders:
        if not isinstance(entry, bytes) or len(entry) > 2048:
            continue
        match = PATTERN.match(entry)
        flags = {flag.lower() for flag in match.group(1).split()} if match else set()
        if match and b'\\trash' in flags and b'\\noselect' not in flags:
            target = match.group(2)
            if target.lower() not in (b'inbox', b'"inbox"'):
                return target
    # Some servers do not advertise SPECIAL-USE but still have a conventional
    # trash folder; accept it by name before giving up.
    for entry in folders:
        if not isinstance(entry, bytes) or len(entry) > 2048:
            continue
        match = PATTERN.match(entry)
        if not match:
            continue
        flags = {flag.lower() for flag in match.group(1).split()}
        if b'\\noselect' in flags:
            continue
        name = decode_utf7(unquote(match.group(2).decode('ascii', 'replace'))).casefold()
        if name in TRASH_FALLBACK_NAMES:
            return match.group(2)
    return None


def find_trash(client):
    status, folders = client.list()
    if status != 'OK' or not folders:
        raise RuntimeError('Could not find the server trash folder')
    trash = trash_from_entries(folders)
    if trash is None:
        raise RuntimeError('The server did not identify a trash folder')
    return trash


def find_folder(client, special, fallback_names=()):
    status, entries = client.list()
    if status != 'OK':
        raise RuntimeError('Could not list the server folders')
    if not entries:
        return None
    fallback = None
    for entry in entries:
        if not isinstance(entry, bytes):
            continue
        match = PATTERN.match(entry)
        if not match:
            continue
        flags = {flag.lower() for flag in match.group(1).split()}
        if b'\\noselect' in flags:
            continue
        target = match.group(2)
        if special in flags:
            return target.decode('ascii', 'replace')
        if fallback_names and fallback is None:
            name = decode_utf7(unquote(target.decode('ascii', 'replace'))).casefold()
            if name in fallback_names:
                fallback = target.decode('ascii', 'replace')
    return fallback


def require_ok(result, message):
    if result[0] != 'OK':
        raise RuntimeError(message)
    return result[1]


def request_folder(req):
    folder = req.get('folder', 'INBOX')
    if not isinstance(folder, str) or not folder or len(folder) > 1024 or re.search(r'[\r\n\x00]', folder):
        raise ValueError('Invalid folder')
    return folder


def safe_folders(client):
    # A folder list is a convenience: a server that refuses LIST still lets
    # the inbox itself be read.
    try:
        return list_folders(client)
    except Exception:
        return []


# Copies the message just sent into the server's Sent folder. A failure here
# must never fail the send: the message has already left.
def save_sent_copy(req, raw, sslctx):
    try:
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            target = find_folder(client, b'\\sent', SENT_FALLBACK_NAMES)
            if not target:
                return False, ''
            status, _ = client.append(target, r'(\Seen)', imaplib.Time2Internaldate(time.time()), raw)
            if status != 'OK':
                return False, 'The server refused the copy'
            return True, ''
    except Exception as exc:
        return False, str(exc)


def main(req):
    sslctx = ssl.create_default_context()
    if req['action'] == 'folders':
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            return {'folders': safe_folders(client)}
    if req['action'] == 'inbox':
        folder = request_folder(req)
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            client.select(folder, readonly=True)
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
            ordered = sorted(selected, key=int, reverse=True)
            messages, received = fetch_summaries(client, ordered, unseen_set)
            omitted += len((unseen_set & selected) - received)
            return {'messages': messages, 'unreadOmitted': omitted, 'folders': safe_folders(client)}
    if req['action'] == 'search':
        folder = request_folder(req)
        query = req.get('query')
        if not isinstance(query, str) or not query.strip() or len(query) > 500 or re.search(r'[\r\n\x00]', query):
            raise ValueError('Invalid search query')
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            client.select(folder, readonly=True)
            try:
                if query.isascii():
                    criterion = '"' + query.replace('\\', '\\\\').replace('"', '\\"') + '"'
                    typ, data = client.uid('search', 'CHARSET', 'UTF-8', 'TEXT', criterion)
                else:
                    # A non-ASCII search key cannot travel on the command line;
                    # imaplib sends it as a literal after the command.
                    client.literal = query.encode('utf-8')  # type: ignore[assignment]
                    typ, data = client.uid('search', 'CHARSET', 'UTF-8', 'TEXT')
            except imaplib.IMAP4.error:
                if not query.isascii():
                    raise
                typ, data = client.uid('search', 'TEXT', '"' + query.replace('\\', '\\\\').replace('"', '\\"') + '"')
            if typ != 'OK' or not data: raise RuntimeError('Search failed')
            uids = data[0].split() if data[0] else []
            if any(not uid.isdigit() for uid in uids): raise RuntimeError('Invalid IMAP message ID')
            ordered = sorted(set(uids[-200:]), key=int, reverse=True)
            messages, _ = fetch_summaries(client, ordered, set())
            return {'messages': messages, 'search': query, 'folders': safe_folders(client)}
    if req['action'] == 'read':
        uid = req['uid']
        if not uid.isascii() or not uid.isdigit(): raise ValueError('Invalid message ID')
        folder = request_folder(req)
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            client.select(folder, readonly=False)
            typ, size = client.uid('fetch', uid, '(RFC822.SIZE)')
            found = re.search(rb'RFC822.SIZE (\d+)', size[0] if size else b'')
            if typ != 'OK' or not found or int(found.group(1)) > MAX_MESSAGE_BYTES: raise RuntimeError('Message is unavailable or larger than 40 MB')
            typ, data = client.uid('fetch', uid, '(BODY[])')
            if typ != 'OK' or not data or not isinstance(data[0], tuple): raise RuntimeError('Could not fetch message')
            msg = email.message_from_bytes(data[0][1], policy=email.policy.default)
            body = message_text(msg)
            attachments = []
            for index, part in enumerate(attachment_parts(msg)):
                payload = attachment_payload(part)
                attachments.append({'index': index, 'filename': attachment_name(part, index),
                                    'contentType': part.get_content_type(), 'size': len(payload)})
            from_addresses = address_list(msg.get('From'))
            return {'uid': uid, 'body': str(body)[:500000],
                    'from': decoded(msg.get('From'))[:500],
                    'fromAddress': from_addresses[0] if from_addresses else '',
                    'to': address_list(msg.get('To')), 'cc': address_list(msg.get('Cc')),
                    'replyTo': address_list(msg.get('Reply-To')),
                    'subject': decoded(msg.get('Subject'))[:500],
                    'date': decoded(msg.get('Date'))[:200],
                    'messageId': (msg.get('Message-ID') or '').strip()[:500],
                    'references': ' '.join((msg.get('References') or '').split())[:4000],
                    'attachments': attachments}
    if req['action'] == 'attachment':
        uid = req.get('uid', '')
        index = req.get('index')
        path = req.get('path')
        if not isinstance(uid, str) or not uid.isascii() or not uid.isdigit():
            raise ValueError('Invalid message ID')
        if not isinstance(index, int) or isinstance(index, bool) or index < 0:
            raise ValueError('Invalid attachment number')
        if not isinstance(path, str) or not path or len(path) > 4096 or '\x00' in path or not os.path.isabs(path):
            raise ValueError('Invalid path')
        directory = os.path.dirname(path)
        if not directory or not os.path.isdir(directory):
            raise RuntimeError('The folder to save into does not exist')
        folder = request_folder(req)
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            client.select(folder, readonly=True)
            typ, size = client.uid('fetch', uid, '(RFC822.SIZE)')
            found = re.search(rb'RFC822.SIZE (\d+)', size[0] if size else b'')
            if typ != 'OK' or not found:
                raise RuntimeError('Could not fetch message')
            if int(found.group(1)) > MAX_MESSAGE_BYTES:
                raise RuntimeError('Message is too large to save attachments')
            typ, data = client.uid('fetch', uid, '(BODY.PEEK[])')
            if typ != 'OK' or not data or not isinstance(data[0], tuple):
                raise RuntimeError('Could not fetch message')
            if len(data[0][1]) > MAX_MESSAGE_BYTES:
                raise RuntimeError('Message is too large to save attachments')
            msg = email.message_from_bytes(data[0][1], policy=email.policy.default)
            parts = attachment_parts(msg)
            if index >= len(parts):
                raise RuntimeError('The attachment is no longer available')
            part = parts[index]
            payload = attachment_payload(part)
            if len(payload) > MAX_ATTACHMENT_BYTES:
                raise RuntimeError('The attachment is larger than 25 MB')
            with open(path, 'wb') as handle:
                handle.write(payload)
            return {'saved': True, 'path': path, 'filename': attachment_name(part, index), 'size': len(payload)}
    if req['action'] == 'flag':
        uid = req.get('uid', '')
        flag = req.get('flag')
        value = bool(req.get('value'))
        if not isinstance(uid, str) or not uid.isascii() or not uid.isdigit():
            raise ValueError('Invalid message ID')
        if flag not in ('seen', 'flagged'):
            raise ValueError('Invalid flag')
        folder = request_folder(req)
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            require_ok(client.select(folder, readonly=False), 'Could not open the folder')
            item = r'(\Seen)' if flag == 'seen' else r'(\Flagged)'
            operation = '+FLAGS.SILENT' if value else '-FLAGS.SILENT'
            require_ok(client.uid('store', uid, operation, item), 'Could not update the message')
            return {'flag': flag, 'value': value}
    if req['action'] == 'move':
        uid = req.get('uid', '')
        target = req.get('target')
        if not isinstance(uid, str) or not uid.isascii() or not uid.isdigit():
            raise ValueError('Invalid message ID')
        if not isinstance(target, str) or not target or len(target) > 1024 or re.search(r'[\r\n\x00]', target):
            raise ValueError('Invalid target folder')
        folder = request_folder(req)
        if unquote(target).casefold() == unquote(folder).casefold():
            raise RuntimeError('The message is already in that folder')
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            require_ok(client.select(folder, readonly=False), 'Could not open the folder')
            data = require_ok(client.uid('fetch', uid, '(UID)'), 'Could not find message')
            if not data or not any(isinstance(item, bytes) and re.search(rb'\bUID\s+' + uid.encode() + rb'\b', item) for item in data):
                raise RuntimeError('Message is no longer in the folder')
            if 'MOVE' in client.capabilities:
                require_ok(client.uid('move', uid, target), 'Could not move message')
            elif 'UIDPLUS' in client.capabilities:
                require_ok(client.uid('copy', uid, target), 'Could not copy message')
                require_ok(client.uid('store', uid, '+FLAGS.SILENT', r'(\Deleted)'), 'Copied, but could not remove the message from the folder')
                require_ok(client.uid('expunge', uid), 'Copied, but could not finish removing the message')
            else:
                raise RuntimeError('Server cannot safely move messages')
            return {'moved': True, 'target': target}
    if req['action'] == 'delete':
        uid = req.get('uid', '')
        if not isinstance(uid, str) or not uid.isascii() or not uid.isdigit():
            raise ValueError('Invalid message ID')
        folder = request_folder(req)
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            trash = find_trash(client)
            require_ok(client.select(folder, readonly=False), 'Could not open the folder')
            data = require_ok(client.uid('fetch', uid, '(UID)'), 'Could not find message')
            if not data or not any(isinstance(item, bytes) and re.search(rb'\bUID\s+' + uid.encode() + rb'\b', item) for item in data):
                raise RuntimeError('Message is no longer in the folder')
            permanent = unquote(trash.decode('ascii', 'replace')).casefold() == unquote(folder).casefold()
            if 'expectedPermanent' in req and req['expectedPermanent'] is not permanent:
                raise RuntimeError('The server trash folder changed; refresh and try again')
            if permanent:
                # Already in the trash: emptying it is a real deletion, and
                # only UID EXPUNGE keeps it to this one message.
                if 'UIDPLUS' not in client.capabilities:
                    raise RuntimeError('Server cannot permanently delete messages safely')
                require_ok(client.uid('store', uid, '+FLAGS.SILENT', r'(\Deleted)'), 'Could not mark message as deleted')
                require_ok(client.uid('expunge', uid), 'Could not permanently delete message')
                return {'deleted': True, 'permanent': True}
            if 'MOVE' in client.capabilities:
                require_ok(client.uid('move', uid, trash), 'Could not move message to trash')
            elif 'UIDPLUS' in client.capabilities:
                require_ok(client.uid('copy', uid, trash), 'Could not copy message to trash')
                require_ok(client.uid('store', uid, '+FLAGS.SILENT', r'(\Deleted)'), 'Copied to trash but could not remove from the folder')
                require_ok(client.uid('expunge', uid), 'Copied to trash but could not finish removing from the folder')
            else:
                raise RuntimeError('Server cannot safely move messages to trash')
            return {'deleted': True}
    if req['action'] == 'mark_all_read':
        folder = request_folder(req)
        with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as client:
            client.login(req['username'], req['password'])
            require_ok(client.select(folder, readonly=False), 'Could not open the folder')
            data = require_ok(client.uid('search', None, 'UNSEEN'), 'Could not find unread messages')
            ids = data[0].split() if data and data[0] else []
            if any(not uid.isdigit() for uid in ids):
                raise RuntimeError('Invalid IMAP message ID')
            for offset in range(0, len(ids), 200):
                require_ok(client.uid('store', b','.join(ids[offset:offset + 200]), '+FLAGS.SILENT', r'(\Seen)'), 'Could not mark every message as read; some may have changed')
            return {'marked': len(ids)}
    if req['action'] == 'send':
        def header(value, limit):
            if not isinstance(value, str):
                return ''
            return re.sub(r'[\r\n]+', ' ', value).strip()[:limit]

        to = header(req.get('to'), 2000)
        if not to:
            raise ValueError('No recipient')
        cc = header(req.get('cc'), 2000)
        bcc = header(req.get('bcc'), 2000)
        msg = EmailMessage()
        msg['From'] = req['username']; msg['To'] = to
        if cc: msg['Cc'] = cc
        if bcc: msg['Bcc'] = bcc
        msg['Subject'] = header(req.get('subject'), 500)
        msg['Date'] = email.utils.formatdate(localtime=True)
        msg['Message-ID'] = email.utils.make_msgid(domain=req['username'].rpartition('@')[2] or 'omamail.local')
        if header(req.get('inReplyTo'), 500):
            msg['In-Reply-To'] = header(req.get('inReplyTo'), 500)
        if header(req.get('references'), 4000):
            msg['References'] = header(req.get('references'), 4000)
        msg.set_content(req.get('body') or '')
        attachments = req.get('attachments') or []
        if not isinstance(attachments, list) or len(attachments) > 20:
            raise ValueError('Invalid attachments')
        total = 0
        forward = req.get('forwardAttachments')
        if forward:
            if not isinstance(forward, dict):
                raise ValueError('Invalid forwarded attachments')
            uid, indices = forward.get('uid'), forward.get('indices')
            if not isinstance(uid, str) or not uid.isascii() or not uid.isdigit():
                raise ValueError('Invalid message ID')
            if (not isinstance(indices, list) or len(indices) + len(attachments) > 20
                    or any(type(i) is not int or i < 0 for i in indices) or len(set(indices)) != len(indices)):
                raise ValueError('Invalid forwarded attachments')
            folder = request_folder({'folder': forward.get('folder')})
            with imaplib.IMAP4_SSL(req['imapHost'], int(req['imapPort']), ssl_context=sslctx, timeout=20) as imap:
                imap.login(req['username'], req['password'])
                require_ok(imap.select(folder, readonly=True), 'Could not open the folder')
                typ, size = imap.uid('fetch', uid, '(RFC822.SIZE)')
                found = re.search(rb'RFC822.SIZE (\d+)', size[0] if size else b'')
                if typ != 'OK' or not found or int(found.group(1)) > MAX_MESSAGE_BYTES:
                    raise RuntimeError('Original message is unavailable or larger than 40 MB')
                typ, data = imap.uid('fetch', uid, '(BODY.PEEK[])')
                if typ != 'OK' or not data or not isinstance(data[0], tuple) or len(data[0][1]) > MAX_MESSAGE_BYTES:
                    raise RuntimeError('Could not fetch the original message')
                parts = attachment_parts(email.message_from_bytes(data[0][1], policy=email.policy.default))
                for index in indices:
                    if index >= len(parts):
                        raise RuntimeError('A forwarded attachment is no longer available')
                    part = parts[index]
                    payload = attachment_payload(part)
                    total += len(payload)
                    if total > MAX_ATTACHMENT_BYTES:
                        raise RuntimeError('Attachments are larger than 25 MB in total')
                    add_attachment(msg, payload, part.get_content_type(), attachment_name(part, index))
        for path in attachments:
            if not isinstance(path, str) or not os.path.isabs(path) or '\x00' in path:
                raise ValueError('Invalid attachment path')
            if not os.path.isfile(path):
                raise RuntimeError('Attachment not found: ' + os.path.basename(path))
            size = os.path.getsize(path)
            total += size
            if total > MAX_ATTACHMENT_BYTES:
                raise RuntimeError('Attachments are larger than 25 MB in total')
            content_type = mimetypes.guess_type(path)[0] or 'application/octet-stream'
            with open(path, 'rb') as handle:
                add_attachment(msg, handle.read(), content_type, os.path.basename(path))
        port = int(req['smtpPort'])
        if port == 465:
            client = smtplib.SMTP_SSL(req['smtpHost'], port, timeout=20, context=sslctx)
        else:
            client = smtplib.SMTP(req['smtpHost'], port, timeout=20)
            client.ehlo(); client.starttls(context=sslctx); client.ehlo()
        with client:
            client.login(req['username'], req['password'])
            refused = client.send_message(msg)
        # The Sent copy keeps everything the recipients saw, minus the Bcc list.
        if bcc: del msg['Bcc']
        saved, error = save_sent_copy(req, msg.as_bytes(), sslctx)
        result: dict = {'sent': True, 'sentCopySaved': saved}
        if isinstance(refused, dict) and refused:
            result['rejectedRecipients'] = list(refused.keys())
        if error: result['sentCopyError'] = error
        return result
    raise ValueError('Unknown action')

if __name__ == '__main__':
    try:
        import email.policy
        request = json.load(sys.stdin)
        print(json.dumps({'ok': True, **main(request)}, ensure_ascii=False))
    except Exception as exc:
        print(json.dumps({'ok': False, 'error': str(exc), 'connection_error': isinstance(exc, (OSError, imaplib.IMAP4.abort, smtplib.SMTPServerDisconnected)) and not isinstance(exc, ssl.SSLCertVerificationError), 'authentication_error': isinstance(exc, smtplib.SMTPAuthenticationError)}, ensure_ascii=False))
