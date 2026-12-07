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
UI_PASSWORD = 'local-ui-password-' + 'z'*32
ADMIN_PASSWORD = 'local-admin-password-' + 'a'*32
ACCESS, SECRET = 'local-access', 'local-secret'
objects, rows, calls = {}, {}, []
DICTIONARY = ["Movie","movie","MOVIE","Movies","movies","Season","season","Episode","episode","Subtitles","subtitles","Subs","subs","Sample","sample","English","Dutch","German","French","Spanish","1080p","720p","2160p","480p","BluRay","BLURAY","bluray","WEB","WEBRip","WEB-DL","HDR","HDR10","DV","HEVC","AVC","x264","x265","H264","H265","AAC","AC3","DTS","FLAC","Atmos","REMUX","Remux","REPACK","PROPER","MULTI","Dual","Audio","audio","Video","video","Complete","complete","Collection","collection","Disc","disc","Bonus","Extras","extras","mkv","mp4","avi","srt","ass","nfo","txt","jpg","png","zip","rar","pdf","mp3","flac","iso","epub","README","readme",".","_","-"," ","(",")","[","]","/"]

def decode_rowbinary(body):
    pos = 0
    def take(n):
        nonlocal pos
        value = body[pos:pos+n]
        assert len(value) == n
        pos += n
        return value
    def integer(n):
        return int.from_bytes(take(n), 'little')
    def length():
        value = shift = 0
        while True:
            byte = integer(1)
            value |= (byte & 127) << shift
            if byte < 128:
                return value
            shift += 7
    def array(read):
        return [read() for _ in range(length())]
    def string():
        return take(length())
    def decode(ids, literals):
        values = iter(literals)
        result = b''.join(DICTIONARY[x-1].encode() if x else next(values) for x in ids)
        assert next(values, None) is None
        return result
    while pos < len(body):
        key, digest = take(20).hex(), take(32).hex()
        size, raw_size, version = integer(8), integer(4), integer(1)
        assert version == 1
        name = decode(array(lambda: integer(1)), array(string)).decode()
        parents = array(lambda: integer(4))
        ids = array(lambda: array(lambda: integer(1)))
        literals = array(lambda: array(string))
        files, sizes = array(lambda: integer(4)), array(lambda: integer(8))
        assert len(parents) == len(ids) == len(literals)
        assert len(files) == len(sizes)
        assert all(parent < idx for idx, parent in enumerate(parents, 1))
        assert all(0 < idx <= len(parents) for idx in files)
        yield dict(infohash=key, raw_sha256=digest, name=name, size_bytes=size,
                   path_components=[decode(i, l).hex() for i, l in zip(ids, literals)],
                   path_parents=parents, file_nodes=files, file_sizes=sizes)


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
        if sql in ('EXISTS TABLE torrents', 'EXISTS TABLE torrents_v3'):
            return self.reply(200, b'1\n' if sql.endswith('torrents') else b'0\n')
        if sql.startswith('SELECT count() FROM (SELECT 1 FROM torrents LIMIT 1)'):
            return self.reply(200, b'0\n')
        if sql.startswith('INSERT'):
            calls.append('insert')
            assert 'FORMAT RowBinary' in sql
            for row in decode_rowbinary(body):
                rows[row['infohash']] = row
            return self.reply(200)
        if sql == 'EXISTS TABLE media_links':
            return self.reply(200, b'1\n')
        if 'FROM media_links FINAL' in sql:
            return self.reply(200)
        if 'FROM system.parts' in sql:
            return self.reply(200, b'{"table":"torrents_v2","physical_rows":1,"disk_bytes":128}\n')
        if 'AS parents' in sql:
            row = rows.get(p['param_hash'][0])
            if not row:
                return self.reply(200)
            result = dict(infohash=row['infohash'], name=row['name'], size_bytes=row['size_bytes'], total=len(row['file_nodes']), parents=row['path_parents'], components=row['path_components'], nodes=row['file_nodes'], sizes=row['file_sizes'])
            return self.reply(200, (json.dumps(result)+'\n').encode())
        if sql.startswith('SELECT 1'):
            return self.reply(200)
        if 'WHERE t.infohash IN' in sql:
            result = [dict(infohash=k, raw_sha256=rows[k]['raw_sha256']) for k in re.findall(r"'([0-9a-f]{40})'", sql) if k in rows]
        elif 'positionCaseInsensitiveUTF8' in sql:
            descending = 'ORDER BY t.infohash DESC' in sql
            after = p['param_after'][0]
            lo, hi = int(p.get('param_min', ['0'])[0]), int(p.get('param_max', [str(2**64-1)])[0])
            result = [r for k, r in sorted(rows.items(), reverse=descending) if (not after or (k < after if descending else k > after)) and lo <= r['size_bytes'] <= hi and p['param_q'][0].lower() in r['name'].lower() and ('length(t.file_node) > 1' not in sql or len(r['file_nodes']) > 1) and ('length(t.file_node) = 1' not in sql or len(r['file_nodes']) == 1)][:int(p['param_limit'][0])]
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
    env = dict(os.environ, BACKEND_PORT=str(port), INGEST_TOKEN=TOKEN, METRICS_TOKEN=METRICS_TOKEN, INDEX_SCHEMA='v2', FILE_MATCH_INDEX='false', UI_PASSWORD=UI_PASSWORD, ADMIN_PASSWORD=ADMIN_PASSWORD, TMDB_READ_TOKEN='', TMDB_POSTERS='false',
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
        raw = b'd6:lengthi1e4:name7:fixturee'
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
        # Native UI uses an independent read-only Basic credential.
        basic = 'Basic ' + base64.b64encode(('bitmagnet:'+UI_PASSWORD).encode()).decode()
        def ui_request(path, auth=basic, method='GET'):
            req = urllib.request.Request(url+path, headers={'Authorization': auth}, method=method)
            try:
                with urllib.request.urlopen(req, timeout=5) as res:
                    return res.status, res.read(), res.headers
            except urllib.error.HTTPError as err:
                return err.code, err.read(), err.headers
        code, _, hdr = ui_request('/ui', 'Bearer '+TOKEN)
        assert code == 401 and hdr['WWW-Authenticate'].startswith('Basic')
        code, html, hdr = ui_request('/ui?q=fixture')
        assert code == 200 and b'fixture' in html and infohash.encode() in html
        assert b'<script' not in html and UI_PASSWORD.encode() not in html
        assert hdr['Cache-Control'] == 'no-store' and 'default-src' in hdr['Content-Security-Policy']
        assert ui_request('/ui?limit=999')[0] == 400
        assert ui_request('/ui', method='POST')[0] == 405
        assert ui_request('/v1/torrents')[0] == 401
        assert ui_request('/metrics')[0] == 401
        assert ui_request('/v1/metadata/batch', method='POST')[0] == 401
        status, html, _ = ui_request('/ui?q=%3Cscript%3E')
        assert status == 200 and b'&lt;script&gt;' in html and b'<script>' not in html
        assert ui_request('/ui?min_mib=1')[0] == 200 and b'No matching records' in ui_request('/ui?min_mib=1')[1]
        assert ui_request('/ui?files=single&order=desc')[0] == 200
        assert ui_request('/ui?min_mib=2&max_mib=1')[0] == 400
        status, detail, _ = ui_request('/ui/detail?hash='+infohash)
        assert status == 200 and b'Files and directories' in detail and b'fixture' in detail
        assert ui_request('/ui/detail?hash='+'0'*40)[0] == 404
        assert ui_request('/ui/detail?hash='+infohash+'&offset=1')[0] == 400
        admin = 'Basic ' + base64.b64encode(('admin:'+ADMIN_PASSWORD).encode()).decode()
        assert ui_request('/admin')[0] == 401
        code, dashboard, headers = ui_request('/admin', admin)
        assert code == 200 and b'ClickHouse' in dashboard and b'torrents_v2' in dashboard
        assert ADMIN_PASSWORD.encode() not in dashboard
        assert ui_request('/admin/tmdb', admin, 'POST')[0] == 400
        assert ui_request('/v1/torrents', admin)[0] == 401
        assert len(objects) == len(rows) == 1
        assert rows[infohash]['path_components'] == [b'fixture'.hex()]
        assert rows[infohash]['file_sizes'] == [1]
        print('HTTP adapter test passed: signed S3, Zstd frame, ClickHouse insert, replay, query, health, metrics')
    finally:
        proc.terminate()
        proc.wait(timeout=10)
        mock.shutdown()
        mock.server_close()

if __name__ == '__main__':
    main()
