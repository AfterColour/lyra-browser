"""A stand-in for Google's sign-in and Drive, for trying the synchronization on this computer:
    python tests/sync/drive.py [port] [folder]
Lyra: LYRA_SYNC_SERVER=http://127.0.0.1:8795. It answers only what Lyra asks for, and checks that
Lyra asks for it the way Google wants it (the names of the fields, the proof of the sign-in).
GET /state shows the names and sizes of the files; /break?n=3 fails the next three requests,
/expire makes the access tokens invalid, /revoke-all signs everybody out."""
import base64, hashlib, html, json, os, re, secrets, sys, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from threading import Lock
from urllib.parse import parse_qs, quote, urlsplit

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8795
KEEP = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else None      # the files stay there for the next start
SCOPE = 'https://www.googleapis.com/auth/drive.appdata'
files, codes, access, refresh = {}, {}, {}, set()
lock, broken = Lock(), [0]

if KEEP and os.path.exists(KEEP + '/index.json'):
    saved = json.load(open(KEEP + '/index.json', encoding='utf-8'))
    refresh.update(saved['refresh'])
    for f in saved['files']:
        files[f['id']] = (f, open(f'{KEEP}/{f["id"]}', 'rb').read())


def keep():
    if KEEP:
        os.makedirs(KEEP, exist_ok=True)
        for i, (_, data) in files.items():
            open(f'{KEEP}/{i}', 'wb').write(data)
        json.dump({'refresh': list(refresh), 'files': [f for f, _ in files.values()]}, open(KEEP + '/index.json', 'w', encoding='utf-8'))


def entry(i, name, data):
    now = time.time()
    f = {'id': i, 'name': name, 'md5Checksum': hashlib.md5(data).hexdigest(),
         'modifiedTime': time.strftime('%Y-%m-%dT%H:%M:%S', time.gmtime(now)) + '.%03dZ' % (now % 1 * 1000)}
    files[i] = (f, data)
    keep()
    return f


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, fmt, *args):
        print(time.strftime('%H:%M:%S'), self.command, self.path.split('?')[0], args[1], flush=True)

    def answer(self, status, body=b'', kind='application/json', head=()):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        self.send_response(status)
        for k, v in head:
            self.send_header(k, v)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def error(self, status, reason):
        self.answer(status, {'error': {'code': status, 'errors': [{'reason': reason}], 'message': reason}})

    def handle_any(self):
        u = urlsplit(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        body = self.rfile.read(int(self.headers.get('Content-Length') or 0))
        form = {k: v[0] for k, v in parse_qs(body.decode('latin-1')).items()} if u.path in ('/token', '/revoke') else {}
        with lock:
            self.route(u.path, q, body, form)
    do_GET = do_POST = do_PATCH = do_DELETE = handle_any

    def route(self, path, q, body, form):
        if path == '/state':
            return self.answer(200, [{'name': f['name'], 'size': len(d), 'at': f['modifiedTime']} for f, d in files.values()])
        if path == '/break':
            broken[0] = int(q.get('n', 1))
            return self.answer(200, {})
        if path == '/expire':
            access.clear()
            return self.answer(200, {})
        if path == '/revoke-all':
            access.clear(); refresh.clear(); keep()
            return self.answer(200, {})
        if path == '/auth':
            need = {'response_type': 'code', 'client_id': 'lyra-test', 'scope': SCOPE, 'code_challenge_method': 'S256', 'access_type': 'offline'}
            wrong = [k for k, v in need.items() if q.get(k) != v]
            if wrong or not q.get('state') or len(q.get('code_challenge', '')) != 43:
                return self.answer(400, ('wrong: ' + ', '.join(wrong)).encode(), 'text/plain')
            code = secrets.token_urlsafe(16)
            codes[code] = (q['code_challenge'], q['redirect_uri'])
            go = html.escape(f'{q["redirect_uri"]}{"&" if "?" in q["redirect_uri"] else "?"}state={quote(q["state"])}&')
            page = f'''<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width"><title>Test sign-in</title>
<body style="font:18px system-ui;margin:3em"><h1>Test drive</h1><p>Lyra wants to keep its own files on this drive.</p>
<p><a id=yes href="{go}code={quote(code)}&amp;scope={quote(SCOPE)}">Allow</a> &nbsp; <a id=no href="{go}error=access_denied">Cancel</a></p>'''
            return self.answer(200, page.encode(), 'text/html; charset=utf-8')
        if path == '/token':
            if form.get('client_id') != 'lyra-test':
                return self.answer(401, {'error': 'invalid_client'})
            out = {'expires_in': 3599, 'scope': SCOPE, 'token_type': 'Bearer'}
            if form.get('grant_type') == 'authorization_code':
                challenge, redirect = codes.pop(form.get('code'), ('', ''))
                proof = base64.urlsafe_b64encode(hashlib.sha256(form.get('code_verifier', '').encode()).digest()).decode().rstrip('=')
                if proof != challenge or redirect != form.get('redirect_uri'):
                    return self.answer(400, {'error': 'invalid_grant'})
                out['refresh_token'] = secrets.token_urlsafe(24)
                refresh.add(out['refresh_token'])
                keep()
            elif form.get('grant_type') != 'refresh_token' or form.get('refresh_token') not in refresh:
                return self.answer(400, {'error': 'invalid_grant'})
            out['access_token'] = secrets.token_urlsafe(24)
            access[out['access_token']] = 1
            return self.answer(200, out)
        if path == '/revoke':
            if form.get('token') in refresh:                 # like Google: the right of Lyra as a whole, on every device
                access.clear(); refresh.clear()
            keep()
            return self.answer(200, {})

        if self.headers.get('Authorization', '')[7:] not in access:
            return self.error(401, 'authError')
        if broken[0]:
            broken[0] -= 1
            return self.error(503, 'backendError')
        if path == '/drive/v3/about':
            return self.answer(200, {'user': {'emailAddress': 'test@drive.example'}})
        if path == '/drive/v3/files' and self.command == 'GET':
            if q.get('spaces') != 'appDataFolder':
                return self.error(403, 'insufficientFilePermissions')
            # two to a page, so that the paging is tried
            items, at = [f for f, _ in files.values()], int(q.get('pageToken', 0))
            out = {'files': items[at:at + 2]}
            if at + 2 < len(items):
                out['nextPageToken'] = str(at + 2)
            return self.answer(200, out)
        if path == '/upload/drive/v3/files' and self.command == 'POST' and q.get('uploadType') == 'multipart':
            line = re.search('boundary=(.+)', self.headers['Content-Type']).group(1).encode()
            _, meta, data, end = body.split(b'--' + line)
            meta = json.loads(meta.split(b'\r\n\r\n', 1)[1])
            data = data.split(b'\r\n\r\n', 1)[1][:-2]
            if meta['parents'] != ['appDataFolder'] or end.strip() != b'--':
                return self.error(403, 'insufficientFilePermissions')
            return self.answer(200, entry(secrets.token_urlsafe(12), meta['name'], data))
        m = re.fullmatch(r'(/upload)?/drive/v3/files/([\w-]+)', path)
        if not m or m.group(2) not in files:
            return self.error(404, 'notFound')
        f, data = files[m.group(2)]
        if self.command == 'PATCH' and m.group(1) and q.get('uploadType') == 'media':
            return self.answer(200, entry(f['id'], f['name'], body))
        if self.command == 'DELETE':
            del files[f['id']]
            keep()
            return self.answer(204)
        if self.command == 'GET' and q.get('alt') == 'media':
            return self.answer(200, data, 'application/octet-stream')
        self.error(400, 'badRequest')


print(f'http://127.0.0.1:{PORT}', flush=True)
ThreadingHTTPServer(('127.0.0.1', PORT), Handler).serve_forever()
