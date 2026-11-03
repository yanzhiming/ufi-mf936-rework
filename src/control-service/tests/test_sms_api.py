#!/usr/bin/env python3
"""Host regression tests for the AT SMS engine endpoints (review fixes #6 #7 #15 #16 #17 #14).

Runs ss-api against a fake modem on a PTY. No real device, no real SMS.
Covers:
  - list/unread filtering with consistent counts (#15), stat kept for the UI
  - +CMS ERROR on CMGL is an error, not an empty success (#16)
  - UCS2-hex sender numbers are decoded (#7)
  - JSON escapes in /api/sms/send are unescaped (#6)
  - send: prompt stage, CMS ERROR, unknown outcome on timeout (#16)
  - delete identity check: mismatch refuses CMGD (#17)
  - a slowloris connection cannot starve other clients (#14)
"""
import http.client
import json
import os
from pathlib import Path
import pty
import queue as queue_mod
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = Path(__file__).resolve().parent
SERVICE = HERE.parent

ucs2 = lambda s: ''.join(f'{ord(c):04X}' for c in s)

CMD_RE = re.compile(r'AT\+CMGS="([0-9A-F]+)"')

class FakeModem:
    """Minimal scripted AT modem. handlers: dict cmd-prefix -> response bytes."""

    def __init__(self):
        self.master, self.slave_fd = pty.openpty()
        self.slave_name = os.ttyname(self.slave_fd)  # 保持打开，避免 master EIO
        self.script = {}      # prefix -> bytes response (for exact commands)
        self.cmgl_response = b'\r\nOK\r\n'
        self.cmgs_prompt = b'\r\n> '
        self.cmgs_final = b'\r\n+CMGS: 12\r\n\r\nOK\r\n'
        self.sent_bodies = []   # decoded UCS2 texts submitted after '>'
        self.cmgd_cmds = []
        self.cmgd_response = b'\r\nOK\r\n'
        self.cmgs_prompt_seen = 0
        self.cmgs_fail_after_prompt = None  # override final response
        self.no_reply_after_body = False
        self.lock = threading.Lock()
        self.buf = b''
        self.stop = False
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _send(self, data):
        os.write(self.master, data)

    def _handle(self, cmd):
        if os.environ.get('SS_SMS_DEBUG'): print('MODEM CMD:', cmd, flush=True)
        with self.lock:
            for prefix, resp in self.script.items():
                if cmd.startswith(prefix):
                    self._send(resp)
                    return
            if cmd.startswith('AT+CMGL'):
                self._send(self.cmgl_response)
                return
            if cmd.startswith('AT+CMGD'):
                m = re.match(r'AT\+CMGD=(\d+)', cmd)
                if m:
                    self.cmgd_cmds.append(int(m.group(1)))
                self._send(self.cmgd_response)
                return
            m = CMD_RE.match(cmd)
            if m:
                self.cmgs_prompt_seen += 1
                self._send(self.cmgs_prompt)
                return
            self._send(b'\r\nOK\r\n')

    def _run(self):
        while not self.stop:
            try:
                data = os.read(self.master, 4096)
            except OSError as e:
                if os.environ.get('SS_SMS_DEBUG'): print('MODEM READ ERR', e, flush=True)
                break
            if not data:
                break
            self.buf += data
            # 正文阶段：等待 Ctrl-Z
            if self.cmgs_prompt_seen > len(self.sent_bodies) + self._failed_prompts():
                idx = self.buf.find(b'\x1a')
                if idx >= 0:
                    body = self.buf[:idx]
                    self.buf = self.buf[idx+1:]
                    try:
                        self.sent_bodies.append(bytes.fromhex(body.decode('ascii', 'replace')))
                    except ValueError:
                        self.sent_bodies.append(body)
                    if self.no_reply_after_body:
                        continue  # 永不回应：发送结果未知
                    self._send(self.cmgs_fail_after_prompt or self.cmgs_final)
                continue
            while b'\r' in self.buf:
                line, _, rest = self.buf.partition(b'\r')
                self.buf = rest
                cmd = line.decode('ascii', 'replace').strip()
                if cmd:
                    self._handle(cmd)

    def _failed_prompts(self):
        return 0

    def close(self):
        self.stop = True
        for fd in (self.master, self.slave_fd):
            try:
                os.close(fd)
            except OSError:
                pass
        self.thread.join(timeout=2)


def port():
    s = socket.socket(); s.bind(('127.0.0.1', 0)); p = s.getsockname()[1]; s.close(); return p


def start_service(root, upstream_port, modem, service_port):
    if os.environ.get('SS_API_TEST_ARM') == '1':
        command = ['qemu-arm-static', str(SERVICE / 'ss-api-arm')]
    else:
        binary = root / 'ss-api-test'
        subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', '-O2',
                        str(SERVICE / 'ss-api.c'), str(SERVICE / 'at_sms.c'),
                        '-o', str(binary)], check=True)
        command = [str(binary)]
    env = {**os.environ,
           'SS_API_ROOT': str(root),
           'SS_API_BIND': '127.0.0.1',
           'SS_API_PORT': str(service_port),
           'SS_API_UPSTREAM_PORT': str(upstream_port),
           'SS_API_AT_PORT': modem.slave_name,
           'SS_API_SMS_SEND_TIMEOUT_MS': '1500',
           'SS_API_SMS_CACHE_TTL': '0'}
    return subprocess.Popen(command, env=env)


def req(port_no, method, path, body=None, headers=None, timeout=30):
    c = http.client.HTTPConnection('127.0.0.1', port_no, timeout=timeout)
    c.request(method, path, body=body, headers=headers or {})
    r = c.getresponse()
    data = r.read()
    out = (r.status, data)
    c.close()
    return out


def check(ok, msg):
    if not ok:
        raise AssertionError(msg)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / 'current/www').mkdir(parents=True)
        (root / 'api.token').write_text('a' * 64 + '\n')
        (root / 'api.token').chmod(0o600)
        upstream = socket.socket()
        upstream.bind(('127.0.0.1', 0))
        upstream.listen(1)
        upstream_port = upstream.getsockname()[1]
        upstream.close()
        modem = FakeModem()
        p = port()
        server = start_service(root, upstream_port, modem, p)
        auth = {'Authorization': 'Bearer ' + 'a' * 64}
        try:
            for _ in range(100):
                try:
                    req(p, 'GET', '/api/auth-check', headers=auth)
                    break
                except OSError:
                    time.sleep(.05)

            # --- 列表：全量 + 未读过滤、count 一致（#15）---
            addr1 = ucs2('+8613800138000')   # UCS2 hex 号码
            addr2 = ucs2('10086')
            # Firmware variant: literal '+' followed by UCS2-hex digits.
            addr3 = '+' + ucs2('8619951355003')
            modem.cmgl_response = (
                b'\r\n+CMGL: 2,"REC UNREAD","' + addr1.encode() + b'",,"26/11/03,09:00:00+32"\r\n'
                + ucs2('你好').encode() + b'\r\n'
                b'+CMGL: 3,"REC READ","' + addr2.encode() + b'",,"26/11/03,09:05:00+32"\r\n'
                + ucs2('第二条').encode() + b'\r\n'
                b'+CMGL: 4,"STO SENT","' + addr2.encode() + b'",,"26/11/02,08:00:00+32"\r\n'
                + ucs2('已发件').encode() + b'\r\n'
                b'+CMGL: 5,"STO UNSENT","' + addr2.encode() + b'"\r\n'
                + ucs2('草稿').encode() + b'\r\n'
                b'+CMGL: 6,"REC READ","' + addr3.encode() + b'",,"26/11/03,09:10:00+32"\r\n'
                + ucs2('混合号码编码').encode() + b'\r\n'
                b'\r\nOK\r\n')
            st, body = req(p, 'GET', '/api/sms/list?stat=all', headers=auth)
            j = json.loads(body)
            check(st == 200 and j['ok'], f'list ok: {st} {body[:200]}')
            check(j['count'] == 5, f"count matches array ({j['count']} vs {len(j['messages'])})")
            check(j['unread'] == 1, f"unread total {j['unread']}")
            check(j['messages'][0]['addr'] == '+8613800138000',
                  f"UCS2 号码解码: {j['messages'][0]['addr']!r}")
            check(next(m for m in j['messages'] if m['index'] == 6)['addr'] == '+8619951355003',
                  f"字面量加号+UCS2 数字解码: {next(m for m in j['messages'] if m['index'] == 6)['addr']!r}")
            check(j['messages'][0]['text'] == '你好', 'UCS2 正文解码')
            check(any(m['stat'] == 'STO UNSENT' for m in j['messages']),
                  'stat 全量保留给界面（草稿可见但不作收件）')
            st, body = req(p, 'GET', '/api/sms/list?stat=unread', headers=auth)
            j2 = json.loads(body)
            check(st == 200 and j2['ok'], 'unread list ok')
            check(j2['count'] == len(j2['messages']) == 1, f"unread count 一致: {j2}")
            check(j2['messages'][0]['stat'] == 'REC UNREAD', 'unread 只含未读')
            st, body = req(p, 'GET', '/api/sms/unread', headers=auth)
            check(json.loads(body)['count'] == 1, 'unread 计数')

            # --- CMGL 的 +CMS ERROR 不再是空列表成功（#16）---
            modem.cmgl_response = b'\r\n+CMS ERROR: 500\r\n'
            st, body = req(p, 'GET', '/api/sms/list?stat=all', headers=auth)
            check(st == 503 and json.loads(body)['ok'] is False,
                  f'CMS ERROR -> 503 ok:false: {st} {body[:120]}')
            modem.cmgl_response = b'\r\nOK\r\n'  # 空 SIM
            st, body = req(p, 'GET', '/api/sms/list?stat=all', headers=auth)
            j = json.loads(body)
            check(st == 200 and j['ok'] and j['count'] == 0, '空列表仍是 200 ok')

            # --- 发送：JSON 反转义（#6）+ 正常发送 ---
            modem.cmgl_response = b'\r\nOK\r\n'
            text = '行1\n引号"end\\slash中'
            payload = json.dumps({'number': '10086', 'text': text})
            st, body = req(p, 'POST', '/api/sms/send', payload,
                           {**auth, 'Content-Type': 'application/json'})
            check(st == 200 and json.loads(body)['ok'], f'send ok: {st} {body[:200]}')
            time.sleep(0.3)
            check(modem.sent_bodies, 'modem 收到正文')
            decoded = modem.sent_bodies[-1].decode('utf-16-be')
            check(decoded == text, f'转义后正文完整: {decoded!r}')

            # --- 发送被 +CMS ERROR 拒绝（#16）---
            modem.cmgs_fail_after_prompt = b'\r\n+CMS ERROR: 302\r\n'
            st, body = req(p, 'POST', '/api/sms/send', payload,
                           {**auth, 'Content-Type': 'application/json'})
            check(st == 503 and 'CMS ERROR' in body.decode(),
                  f'CMS ERROR 发送失败: {st} {body[:120]}')
            modem.cmgs_fail_after_prompt = None

            # --- 发送超时 = 结果未知，不是确定成功（#16/#10）---
            modem.no_reply_after_body = True
            st, body = req(p, 'POST', '/api/sms/send', payload,
                           {**auth, 'Content-Type': 'application/json'})
            check(st == 503 and 'unknown' in body.decode(),
                  f'超时返回结果未知: {st} {body[:160]}')
            modem.no_reply_after_body = False

            # --- 删除身份校验（#17）---
            modem.cmgl_response = (
                b'\r\n+CMGL: 9,"REC READ","' + addr2.encode() + b'",,"26/11/03,10:00:00+32"\r\n'
                + ucs2('你好').encode() + b'\r\n\r\nOK\r\n')
            # 号码不匹配 → 拒绝且不下发 CMGD
            st, body = req(p, 'POST', '/api/sms/delete',
                           json.dumps({'index': 9, 'addr': '10010', 'text': '你好'}),
                           {**auth, 'Content-Type': 'application/json'})
            check(st == 503 and 'mismatch' in body.decode(),
                  f'身份不匹配拒绝: {st} {body[:160]}')
            check(modem.cmgd_cmds == [], 'CMGD 未下发')
            # 正文不匹配 → 拒绝
            st, body = req(p, 'POST', '/api/sms/delete',
                           json.dumps({'index': 9, 'addr': '10086', 'text': '别的'}),
                           {**auth, 'Content-Type': 'application/json'})
            check(st == 503, '正文不匹配拒绝')
            check(modem.cmgd_cmds == [], 'CMGD 未下发（正文）')
            # 匹配 → CMGD 下发
            st, body = req(p, 'POST', '/api/sms/delete',
                           json.dumps({'index': 9, 'addr': '10086', 'text': '你好'}),
                           {**auth, 'Content-Type': 'application/json'})
            check(st == 200 and json.loads(body)['ok'], f'匹配删除成功: {st} {body[:120]}')
            check(modem.cmgd_cmds == [9], f'CMGD 下发: {modem.cmgd_cmds}')
            # 索引不存在 → 拒绝
            modem.cmgd_cmds.clear()
            st, body = req(p, 'POST', '/api/sms/delete',
                           json.dumps({'index': 77, 'addr': '10086'}),
                           {**auth, 'Content-Type': 'application/json'})
            check(st == 503 and 'not found' in body.decode(), '不存在的索引拒绝')
            check(modem.cmgd_cmds == [], 'CMGD 未下发（不存在）')
            # 非法 JSON → 400
            st, body = req(p, 'POST', '/api/sms/send', '{"number":"1","text":"a\\q"}',
                           {**auth, 'Content-Type': 'application/json'})
            check(st == 400, f'非法转义 400: {st}')

            # --- 慢连接有界（#14）---
            s1 = socket.create_connection(('127.0.0.1', p), timeout=5)
            s1.sendall(b'GET / HTTP/1.1\r\n')  # 不完整请求，之后沉默
            t0 = time.time()
            st, body = req(p, 'GET', '/api/auth-check', headers=auth)
            waited = time.time() - t0
            check(st == 200, '第二个连接在预算内被处理')
            check(waited < 16, f'等待时间有界 ({waited:.1f}s)')
            s1.close()

            print('PASS: sms api (list/cache, CMS ERROR, UCS2 addr, JSON escapes, '
                  'send result states, delete identity check, bounded slowloris)')
        finally:
            if server.poll() is None:
                server.terminate()
                server.wait(timeout=5)
            modem.close()


if __name__ == '__main__':
    main()
