"""Stand-in for Google's token and Photos upload endpoints. Prints one line per created item."""
import hashlib
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

uploads = {}
failed_once = set()


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers['Content-Length']))
        if self.path == '/token':
            ok = b'refresh_token=fake' in body
            return self.answer(200 if ok else 401, {'access_token': 'good', 'expires_in': 3600})
        if self.headers.get('Authorization') != 'Bearer good':
            return self.answer(401, {'error': 'bad token'})
        if self.path == '/v1/uploads':
            token = 'up-%d' % len(uploads)
            uploads[token] = hashlib.sha256(body).hexdigest()
            return self.answer(200, token)
        if self.path == '/v1/mediaItems:batchCreate':
            item = json.loads(body)['newMediaItems'][0]['simpleMediaItem']
            name, digest = item['fileName'], uploads[item['uploadToken']]
            if 'BAD' in name:
                print('REJECTED', name, flush=True)
                return self.answer(200, {'newMediaItemResults': [{'status': {'code': 3, 'message': 'BAD_IMAGE'}}]})
            if 'ERR' in name and name not in failed_once:
                failed_once.add(name)
                print('ERROR500', name, flush=True)
                return self.answer(500, {'error': 'try later'})
            print('CREATED', name, digest, flush=True)
            return self.answer(200, {'newMediaItemResults': [{'status': {'message': 'Success'}, 'mediaItem': {'id': 'id-' + name}}]})
        self.answer(404, {'error': self.path})

    def answer(self, code, content):
        data = (content if isinstance(content, str) else json.dumps(content)).encode()
        self.send_response(code)
        self.send_header('Content-Length', str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


ThreadingHTTPServer(('127.0.0.1', 8099), Handler).serve_forever()
