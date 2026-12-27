"""One-time Google sign-in. Reads secrets/client.json, writes secrets/config.json for the camera app.

The only permission requested is photoslibrary.appendonly, which can add photos but not read or delete any.
"""
import base64
import hashlib
import json
import os
import pathlib
import secrets
import sys
import urllib.error
import urllib.parse
import urllib.request
import webbrowser
from http.server import BaseHTTPRequestHandler, HTTPServer

SCOPE = 'https://www.googleapis.com/auth/photoslibrary.appendonly'
ROOT = pathlib.Path(__file__).resolve().parent.parent
CLIENT, CONFIG, EXAMPLE = ROOT / 'secrets/client.json', ROOT / 'secrets/config.json', ROOT / 'app/assets/config.example.json'

if not CLIENT.exists():
    sys.exit(f'missing {CLIENT}: download the Desktop app OAuth client JSON from Google Cloud and save it there')
client = json.loads(CLIENT.read_text()).get('installed')
if client is None:
    sys.exit('client.json is not a "Desktop app" client; create one of that type')

state, verifier, answer = secrets.token_urlsafe(16), secrets.token_urlsafe(64), {}


class Callback(BaseHTTPRequestHandler):
    def do_GET(self):
        query = dict(urllib.parse.parse_qsl(urllib.parse.urlparse(self.path).query))
        if query.get('state') == state:
            answer.update(query)
        self.send_response(200 if answer else 400)
        self.end_headers()
        self.wfile.write(b'Done. You can close this tab.' if answer else b'Unexpected request.')

    def log_message(self, *args):
        pass


server = HTTPServer(('127.0.0.1', 0), Callback)
redirect = f'http://127.0.0.1:{server.server_port}'
challenge = base64.urlsafe_b64encode(hashlib.sha256(verifier.encode()).digest()).rstrip(b'=').decode()
url = 'https://accounts.google.com/o/oauth2/v2/auth?' + urllib.parse.urlencode({
    'client_id': client['client_id'], 'redirect_uri': redirect, 'response_type': 'code', 'scope': SCOPE,
    'access_type': 'offline', 'prompt': 'consent', 'state': state,
    'code_challenge': challenge, 'code_challenge_method': 'S256'})
print('Opening your browser. If nothing opens, visit:\n' + url, flush=True)
webbrowser.open(url)
while not answer:
    server.handle_request()
if 'code' not in answer:
    sys.exit('Google sign-in failed: ' + answer.get('error', 'unknown error'))

form = urllib.parse.urlencode({
    'client_id': client['client_id'], 'client_secret': client['client_secret'], 'code': answer['code'],
    'code_verifier': verifier, 'grant_type': 'authorization_code', 'redirect_uri': redirect}).encode()
try:
    tokens = json.load(urllib.request.urlopen('https://oauth2.googleapis.com/token', form, timeout=30))
except urllib.error.HTTPError as e:
    sys.exit(f'Google refused the sign-in: {e.read().decode()}')
if SCOPE not in tokens.get('scope', '').split() or 'refresh_token' not in tokens:
    sys.exit('Google did not grant upload permission; run this again and tick the Google Photos box')

config = json.loads(EXAMPLE.read_text())
config.update(clientId=client['client_id'], clientSecret=client['client_secret'], refreshToken=tokens['refresh_token'])
CONFIG.touch(mode=0o600)
os.chmod(CONFIG, 0o600)
CONFIG.write_text(json.dumps(config, indent=2))
lifetime = tokens.get('refresh_token_expires_in')
print(f'Saved {CONFIG}')
print(f'WARNING: this login expires in {lifetime // 86400} days. Set the app to "In production" and run this again.'
      if lifetime else 'This login has no fixed expiry date.')
