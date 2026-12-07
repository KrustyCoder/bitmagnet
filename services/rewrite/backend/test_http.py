#!/usr/bin/env python3
"""Local HTTP adapter test with fake S3 and ClickHouse (not real database parity)."""
import base64
import hashlib
import hmac
import http.server
import json
import os
import re
import socket
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

TOKEN = 'local-test-token-' + 'x'*32
METRICS_TOKEN = 'local-metrics-token-' + 'y'*32
ACCESS, SECRET = 'local-access', 'local-secret'
objects, rows, calls = {}, {}, []

def sha(data):
    return hashlib.sha256(data).hexdigest()

def sign(key, message):
    return hmac.new(key, message.encode(), hashlib.sha256).digest()

class Mock(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def reply(self, status, body=b'', headers=None):
        self.send_response(status)
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)

    def handle_request(self):
        body = self.rfile.read(int(self.headers.get('Content-Length', 0)))
        parsed = urllib.parse.urlsplit(self.path)
        if parsed.path.startswith('/bucket'):
            # Independently validate the S3 signature, including compressed payload.
            auth = self.headers.get('Authorization', '')
            m = re.fullmatch(r'AWS4-HMAC-SHA256 Credential=([^/]+)/([^,]+),\s*SignedHeaders=([^,]+),\s*Signature=([0-9a-f]{64})', auth)
            if not m or m[1] != ACCESS or self.headers.get('x-amz-content-sha256') != sha(body):
                return self.reply(403)
            date, region, service, end = m[2].split('/')
            assert (region, service, end) == ('us-east-1', 's3', 'aws4_request')
            signed = m[3]
            canonical_headers = ''.join(k + ':' + ' '.join(self.headers[k].split()) + '\n' for k in signed.split(';'))
            canonical = '\n'.join([self.command, parsed.path, parsed.query, canonical_headers, signed, sha(body)])
            timestamp = self.headers['x-amz-date']
            signing_key = sign(sign(sign(sign(('AWS4'+SECRET).encode(), date), region), service), end)
            expected = hmac.new(signing_key, ('AWS4-HMAC-SHA256\n'+timestamp+'\n'+m[2]+'\n'+sha(canonical.encode())).encode(), hashlib.sha256).hexdigest()
            if not hmac.compare_digest(expected, m[4]):
                return self.reply(403)
            if parsed.path == '/bucket':
                return self.reply(200)
            if self.command == 'HEAD':
                if parsed.path not in objects:
                    return self.reply(404)
                return self.reply(200, headers=objects[parsed.path][1])
            if self.command == 'PUT':
                calls.append('put')
                assert body[:4] == b'\x28\xb5\x2f\xfd', 'not Zstd frame'
                objects[parsed.path] = (body, {k: self.headers[k] for k in ('x-amz-meta-raw-sha256', 'x-amz-meta-raw-size')})
                return self.reply(200)
            return self.reply(405)
        expected = 'Basic ' + base64.b64encode(b'user:password').decode()
        if self.headers.get('Authorization') != expected:
            return self.reply(401)
        p = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
        assert p['database'] == ['bitmagnet_rewrite']
        sql = p['query'][0]
        if sql.startswith('INSERT'):
            calls.append('insert')
            for line in body.splitlines():
                row = json.loads(line)
                rows[row['infohash']] = row
            return self.reply(200)
        if sql.startswith('SELECT 1'):
            return self.reply(200)
        if 'WHERE infohash IN' in sql:
            result = [dict(infohash=k, raw_sha256=rows[k]['raw_sha256']) for k in re.findall(r"'([0-9a-f]{40})'", sql) if k in rows]
        elif 'positionCaseInsensitiveUTF8' in sql:
            result = [r for k, r in sorted(rows.items()) if k > p['param_after'][0] and p['param_q'][0].lower() in r['name'].lower()][:int(p['param_limit'][0])]
        else:
            return self.reply(500)
        return self.reply(200, ''.join(json.dumps(r)+'\n' for r in result).encode())

    do_HEAD = do_PUT = do_POST = handle_request


def main():
    mock = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Mock)
    thread = threading.Thread(target=mock.serve_forever, daemon=True)
    thread.start()
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        port = sock.getsockname()[1]
    endpoint = '127.0.0.1:' + str(mock.server_port)
    env = dict(os.environ, BACKEND_PORT=str(port), INGEST_TOKEN=TOKEN, METRICS_TOKEN=METRICS_TOKEN,
               CLICKHOUSE_URL='http://'+endpoint, CLICKHOUSE_USER='user',
               CLICKHOUSE_PASSWORD='password', S3_ENDPOINT=endpoint, S3_TLS='false',
               S3_ACCESS_KEY=ACCESS, S3_SECRET_KEY=SECRET, S3_BUCKET='bucket', S3_REGION='us-east-1')
    proc = subprocess.Popen([sys.argv[1]], env=env)
    url = 'http://127.0.0.1:' + str(port)
    def request(path, data=None, token=TOKEN):
        headers = {'Authorization': 'Bearer '+token, 'Content-Type': 'application/json'}
        try:
            with urllib.request.urlopen(urllib.request.Request(url+path, data, headers), timeout=5) as res:
                return res.status, res.read()
        except urllib.error.HTTPError as err:
            return err.code, err.read()
    try:
        for _ in range(50):
            try:
                if request('/healthz')[0] == 200:
                    break
            except OSError:
                pass
            if proc.poll() is not None:
                raise RuntimeError('backend exited')
            time.sleep(.1)
        else:
            raise RuntimeError('backend did not become ready')
        raw = b'd4:name7:fixturee'
        infohash = hashlib.sha1(raw).hexdigest()
        rec = dict(infohash=infohash, raw_hex=raw.hex(), name_hex=b'fixture'.hex(), size_bytes=1)
        data = json.dumps(dict(version=1, records=[rec, rec])).encode()
        assert request('/v1/metadata/batch', data, 'wrong')[0] == 401
        status, result = request('/v1/metadata/batch', data)
        assert status == 200 and json.loads(result) == dict(inserted=1, already_present=0), (status, result)
        status, result = request('/v1/metadata/batch', data)
        assert status == 200 and json.loads(result) == dict(inserted=0, already_present=1)
        assert calls == ['put', 'insert'], calls
        status, result = request('/v1/torrents?q=fixture&limit=1')
        assert status == 200 and json.loads(result)['infohash'] == infohash
        assert request('/v1/torrents?after='+infohash)[1] == b''
        assert request('/v1/torrents?q=fixture%26more')[1] == b''
        assert request('/metrics')[0] == 401
        assert request('/v1/torrents', token=METRICS_TOKEN)[0] == 401
        status, metrics = request('/metrics', token=METRICS_TOKEN)
        assert status == 200 and b'bitmagnet_rewrite_replayed_total 1' in metrics
        assert b'bitmagnet_rewrite_http_requests_total{route="ingest"} 3' in metrics
        assert b'bitmagnet_rewrite_raw_bytes_inserted_total '+str(len(raw)).encode() in metrics
        assert b'bitmagnet_rewrite_http_duration_seconds_bucket{route="ingest",le="+Inf"} 3' in metrics
        assert len(objects) == len(rows) == 1
        print('HTTP adapter test passed: signed S3, Zstd frame, ClickHouse insert, replay, query, health, metrics')
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        mock.shutdown()
        mock.server_close()

if __name__ == '__main__':
    main()
