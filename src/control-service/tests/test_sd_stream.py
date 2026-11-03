#!/usr/bin/env python3
"""Host-only SD streaming and fail-closed regression; no hardware access."""
import http.client, http.server, json, os, pathlib, socket, subprocess, tempfile, threading, time, urllib.parse
HERE = pathlib.Path(__file__).resolve().parent
SERVICE = HERE.parent
DATA = bytes(range(256)) * 8192
received = []
class Upstream(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        if self.path == '/goform/goform_set_cmd_process':
            b = self.rfile.read(int(self.headers['Content-Length']))
            received.append(('select', urllib.parse.parse_qs(b.decode())))
            payload = b'{"result":{"totalRecord":0,"fileInfo":[]}}'
        elif self.path == '/cgi-bin/test.bin':
            length = int(self.headers['Content-Length']); count = 0; head = b''; tail = b''
            while count < length:
                chunk = self.rfile.read(min(8192, length-count))
                if not chunk: break
                if len(head) < 2048: head += chunk[:2048-len(head)]
                tail = (tail+chunk)[-256:]; count += len(chunk)
            received.append(('upload', count, self.headers.get('Content-Type'), head, tail))
            payload = b'<html>success</html>'
        else:
            self.send_error(404); return
        self.send_response(200); self.send_header('Content-Length',str(len(payload))); self.end_headers(); self.wfile.write(payload)
    def do_GET(self):
        if self.path != '/mmc2/folder/test.bin': self.send_error(404); return
        self.send_response(200); self.send_header('Content-Length',str(len(DATA))); self.end_headers(); self.wfile.write(DATA)
    def log_message(self,*args): pass

def port():
    s=socket.socket(); s.bind(('127.0.0.1',0)); n=s.getsockname()[1]; s.close(); return n
with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp); (root/'api.token').write_text('a'*64+'\n'); (root/'api.token').chmod(0o600)
    upstream=http.server.ThreadingHTTPServer(('127.0.0.1',0), Upstream); threading.Thread(target=upstream.serve_forever,daemon=True).start()
    binary=root/'server'
    def start(enabled):
        args=['cc','-Wall','-Wextra','-Werror','-O2'] + (['-DSS_API_L2_STORAGE=1','-DSD_TICKET_TTL=2'] if enabled else []) + [str(SERVICE/'ss-api.c'),str(SERVICE/'at_sms.c'),'-o',str(binary)]
        subprocess.run(args,check=True); p=port(); env={**os.environ,'SS_API_ROOT':str(root),'SS_API_BIND':'127.0.0.1','SS_API_PORT':str(p),'SS_API_UPSTREAM_PORT':str(upstream.server_port)}
        proc=subprocess.Popen([str(binary)],env=env)
        for _ in range(100):
            try:
                c=http.client.HTTPConnection('127.0.0.1',p,timeout=1);c.request('GET','/api/auth-check',headers={'Authorization':'Bearer '+'a'*64});c.getresponse().read();c.close();break
            except OSError: time.sleep(.02)
        return proc,p
    def req(p, method, path, body=None, headers=None, source=None):
        c=http.client.HTTPConnection('127.0.0.1',p,timeout=20,source_address=source); c.request(method,path,body=body,headers=headers or {});r=c.getresponse();result=(r.status,r.read());c.close();return result
    try:
        proc,p=start(False)
        auth={'Authorization':'Bearer '+'a'*64,'Cookie':'sid=1'}
        target='/api/sd/download?'+urllib.parse.urlencode({'path':'/mmc2/folder/test.bin'})
        assert req(p,'GET',target,headers=auth)[0]==403
        proc.terminate();proc.wait()
        proc,p=start(True); origin=f'http://127.0.0.1:{p}'
        assert req(p,'GET',target)[0]==401
        assert req(p,'GET','/api/sd/download?'+urllib.parse.urlencode({'path':'/mmc2/../etc/passwd'}),headers=auth)[0]==400
        status,data=req(p,'GET',target,headers=auth);assert status==200 and data==DATA
        ticket_headers={**auth,'Origin':origin,'Content-Type':'application/x-www-form-urlencoded'}
        ticket_body=urllib.parse.urlencode({'path':'/mmc2/folder/test.bin'})
        status,data=req(p,'POST','/api/sd/ticket',body=ticket_body,headers=ticket_headers)
        assert status==200
        ticket=json.loads(data)['ticket']; ticket_url='/api/sd/file?ticket='+ticket
        assert req(p,'GET',ticket_url,headers={'Cookie':'sid=wrong'})[0]==403
        assert req(p,'GET',ticket_url,headers={'Cookie':'sid=1'},source=('127.0.0.2',0))[0]==403
        status,data=req(p,'GET',ticket_url,headers={'Cookie':'sid=1'}); assert status==200 and data==DATA
        assert req(p,'GET',ticket_url,headers={'Cookie':'sid=1'})[0]==403
        status,data=req(p,'POST','/api/sd/ticket',body=ticket_body,headers=ticket_headers)
        assert status==200
        ticket=json.loads(data)['ticket']; time.sleep(2.2)
        assert req(p,'GET','/api/sd/file?ticket='+ticket,headers={'Cookie':'sid=1'})[0]==403
        target='/api/sd/upload?'+urllib.parse.urlencode({'path':'/mmc2/folder/test.bin'})
        headers={**auth,'Origin':origin,'Content-Type':'application/octet-stream','X-Device-AD':'A'*64}
        status,data=req(p,'POST',target,body=DATA,headers=headers);assert status==200 and json.loads(data)['ok']
        assert received[-2][0]=='select' and received[-2][1]['path_SD_CARD']==['/mmc2/folder']
        upload=received[-1];assert upload[0]=='upload' and upload[1]>len(DATA) and upload[2].startswith('multipart/form-data; boundary=')
        assert b'name="filename"; filename="test.bin"' in upload[3] and b'path_SD_CARD_time_unix' in upload[3] and upload[4].endswith(b'--\r\n')
        assert req(p,'POST',target,body=b'x',headers={k:v for k,v in headers.items() if k!='X-Device-AD'})[0]==403
        print('PASS: capability gate, auth, path validation, streamed upload/download and single-use expiring tickets')
    finally:
        if proc.poll() is None: proc.terminate();proc.wait()
        upstream.shutdown()
