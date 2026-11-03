#!/usr/bin/env python3
"""Host-only regression checks for the standalone control service."""
import http.client
import http.server
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time
import urllib.parse

HERE = Path(__file__).resolve().parent
SERVICE = HERE.parent                    # src/control-service
ROOT = SERVICE.parents[1]                # 仓库根目录
BIN = SERVICE / 'ss-api'                 # 宿主二进制：cd .. && make 生成

def port():
    s = socket.socket(); s.bind(('127.0.0.1', 0)); p = s.getsockname()[1]; s.close(); return p

class Mock(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200); self.send_header('Set-Cookie', 'test=example; Path=/'); self.end_headers()
        self.wfile.write(('COOKIE=' + self.headers.get('Cookie', '')).encode())
    def do_POST(self):
        data = self.rfile.read(int(self.headers.get('Content-Length', '0')))
        seen.append(data)
        self.send_response(200); self.send_header('Set-Cookie', 'test=example; Path=/'); self.end_headers()
        # 模拟原厂登录结果：正确密码 → result 0，其他 LOGIN → result 3
        if b'goformId=LOGIN' in data:
            ok = data == b'goformId=LOGIN&password=' + b'A' * 64
            self.wfile.write(b'{"result":"' + (b'0' if ok else b'3') + b'"}')
        else:
            self.wfile.write(data)
    def log_message(self, *args): pass

seen = []

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp); (root/'current/www/assets').mkdir(parents=True)
    (root/'current/www/index.html').write_text('FRONTEND'); (root/'current/www/assets/x.js').write_text('JS')
    (root/'api.token').write_text('a'*64+'\n'); (root/'api.token').chmod(0o600)
    binary=root/'server'
    if os.environ.get('SS_API_TEST_ARM') == '1':
        binary=SERVICE/'ss-api-arm'; command=['qemu-arm-static',str(binary)]
    else:
        subprocess.run(['cc','-Wall','-Wextra','-Werror','-O2',str(SERVICE/'ss-api.c'),str(SERVICE/'at_sms.c'),'-o',str(binary)],check=True)
        command=[str(binary)]
    upstream = http.server.HTTPServer(('127.0.0.1',0),Mock)
    threading.Thread(target=upstream.serve_forever,daemon=True).start()
    p=port(); host=f'127.0.0.1:{p}'; origin='http://'+host
    env={**os.environ,'SS_API_ROOT':str(root),'SS_API_BIND':'127.0.0.1','SS_API_PORT':str(p),'SS_API_UPSTREAM_PORT':str(upstream.server_port)}
    import resource
    def limit_stack(): resource.setrlimit(resource.RLIMIT_STACK,(128*1024,128*1024))
    server=subprocess.Popen(command,env=env,preexec_fn=limit_stack if os.environ.get('SS_API_TEST_ARM') == '1' else None)
    def req(method,path,body=None,headers=None):
        c=http.client.HTTPConnection('127.0.0.1',p,timeout=5); c.request(method,path,body=body,headers=headers or {}); r=c.getresponse(); data=r.read(); out=(r.status,dict(r.getheaders()),data); c.close(); return out
    def check(ok,msg):
        if not ok: raise AssertionError(msg)
    try:
        for _ in range(50):
            try: r=req('GET','/'); break
            except OSError: time.sleep(.02)
        check(r[0]==200 and r[2]==b'FRONTEND',r)
        check(req('GET','/assets/x.js')[0]==200,'assets')
        check(req('GET','/assets/%2e%2e/api.token')[0]==404,'path traversal')
        check(req('GET','/api/auth-check')[0]==401,'missing token')
        check(req('GET','/api/auth-check',headers={'Authorization':'Bearer '+'b'*64})[0]==401,'wrong token')
        auth={'Authorization':'Bearer '+'a'*64}
        check(req('GET','/api/auth-check',headers=auth)[0]==200,'authenticated status')
        check(req('GET','/api/auth-check',headers={**auth,'Origin':'https://attacker.example'})[0]==403,'foreign origin')
        check(req('GET','/api/auth-check',headers={**auth,'Host':'attacker.example'})[0]==403,'foreign host')
        post={**auth,'Origin':origin,'Content-Type':'application/json'}
        for method, path in [('GET','/api/status'), ('POST','/api/start'),
                             ('POST','/api/stop'), ('POST','/api/config')]:
            check(req(method,path,'{}' if method == 'POST' else None,post)[0] == 404,
                  'removed proxy API must not be accessible: '+path)
        check(subprocess.run(command+['--check-config'],env=env).returncode != 0,
              'removed proxy command-line option')
        status_src=(ROOT/'src/frontend-vite/src/api.js').read_text().split('export const STATUS_CMDS = [',1)[1].split('].join',1)[0]
        import re
        cmds=','.join(re.findall(r"'([^']+)'",status_src))
        target='/goform/goform_get_cmd_process?'+urllib.parse.urlencode({'isTest':'false','cmd':cmds,'multi_data':'1'})
        check(len(target)>255,'long request fixture')
        r=req('GET',target,headers={**auth,'Cookie':'session=abc'}); check(r[0]==200 and r[2]==b'COOKIE=session=abc' and r[1].get('Set-Cookie')=='test=example; Path=/',r)
        check(req('GET','/goform/goform_get_cmd_process?cmd=passPhrase')[0]==403,'sensitive query')
        for c in ('APN_config3','ipv6_APN_config19','imei','sim_imsi','station_list','RD','WPAPSK1_encode','m_WPAPSK1_encode','sd_card_state'):
            check(req('GET','/goform/goform_get_cmd_process?cmd='+c)[0]==401,'protected read '+c)
            check(req('GET','/goform/goform_get_cmd_process?cmd='+c,headers=auth)[0]==200,'authorized read '+c)
            check(req('GET','/goform/goform_get_cmd_process?cmd='+c,headers={'Authorization':'Bearer '+'b'*64})[0]==401,'wrong token '+c)
        check(req('GET','/goform/goform_get_cmd_process?cmd=LD')[0]==200,'public login challenge')
        check(req('GET','/api/auth-check',headers=auth)[0]==200,'control token check')
        check(req('GET','/api/client-ip')[0]==401,'client address requires token')
        check(json.loads(req('GET','/api/client-ip',headers=auth)[2])['ip']=='127.0.0.1','socket peer address')
        for c in ('station_list','RD','cr_version','Language','EX_SSID1','m_qrcode_display_switch','RemoteManagement','wifi_cur_state','realtime_tx_bytes','monthly_rx_bytes','ConnectionMode','apn_interface_version','pinnumber','puknumber','restore_flag','dhcpEnabled','PortForwardEnable','wan_lte_ca','sim_imsi','spn_name_data','sysIdleTimeToSleep','APN_config3','ipv6_APN_config19','PortForwardRules_9','IPPortFilterRules_4','IPPortFilterRulesv6_2','PortMapRules_0'):
            check(req('GET','/goform/goform_get_cmd_process?cmd='+c,headers=auth)[0]==200,'new read cmd '+c)
        for c in ('passPhrase','ppp_passwd','ipv6_ppp_passwd','tr069_username','APN_configx','APN_config','PortForwardRules_','ADD_IP_PORT_FILETER_V4V6'):
            check(req('GET','/goform/goform_get_cmd_process?cmd='+c)[0]==403,'secret or unknown cmd blocked: '+c)
        login={'Origin':origin,'Cookie':'old=1','Content-Type':'application/x-www-form-urlencoded'}
        r=req('POST','/goform/goform_set_cmd_process','goformId=LOGIN&password='+'A'*64,login)
        check(r[0]==200 and b'"result":"0"' in r[2] and 'Set-Cookie' in r[1],r)
        check(r[1].get('X-Control-Token')=='a'*64,'control token issued on successful login')
        check(req('POST','/goform/goform_set_cmd_process','goformId=LOGIN&goformId=SET_NV',login)[0]==403,'duplicate goformId')
        check(req('POST','/goform/goform_set_cmd_process','goformId=SET_NV',login)[0]==403,'write goform')
        check(req('POST','/goform/goform_set_cmd_process','goformId=LOGIN',{'Content-Type':'application/x-www-form-urlencoded'})[0]==403,'login without origin')
        r=req('POST','/goform/goform_set_cmd_process','goformId=LOGIN&password='+'B'*64,login)
        check(r[0]==200 and b'"result":"3"' in r[2],'failed login reaches upstream')
        check(r[1].get('X-Control-Token') is None,'no token on failed login')
        # mirrored write actions: session cookie plus a well-formed AD token
        wr={**auth,'Origin':origin,'Cookie':'sid=1','Content-Type':'application/x-www-form-urlencoded'}
        wnoc={k:v for k,v in wr.items() if k!='Cookie'}
        ad='ab'*32
        body='goformId=SET_WIFI_INFO&wifiEnabled=1&AD='+ad
        check(req('POST','/goform/goform_set_cmd_process',body,{k:v for k,v in wr.items() if k != 'Authorization'})[0]==403,'write requires control token')
        r=req('POST','/goform/goform_set_cmd_process',body,wr)
        check(r[0]==200 and seen and seen[-1]==body.encode(),r)
        check(req('POST','/goform/goform_set_cmd_process','goformId=SET_WIFI_INFO&wifiEnabled=1',wr)[0]==403,'write without AD')
        check(req('POST','/goform/goform_set_cmd_process','goformId=SET_WIFI_INFO&AD=zz',wr)[0]==403,'write with malformed AD')
        check(req('POST','/goform/goform_set_cmd_process','goformId=SET_WIFI_INFO&AD='+'g'*64,wr)[0]==403,'write with non-hex AD')
        check(req('POST','/goform/goform_set_cmd_process','goformId=SET_NV&AD='+ad,wr)[0]==403,'SET_NV stays blocked')
        for action in ('SEND_SMS','USSD_PROCESS','HTTPSHARE_NEW','DLNA_SETTINGS','SAVE_TSW','UNLOCK_NETWORK'):
            check(req('POST','/goform/goform_set_cmd_process','goformId='+action+'&AD='+ad,wr)[0]==403,'disabled firmware capability '+action)
        check(req('POST','/goform/goform_set_cmd_process','goformId=SET_WIFI_INFO&AD='+ad,wnoc)[0]==403,'write without session cookie')
        check(req('POST','/goform/goform_set_cmd_process','goformId=SET_WEB_LANGUAGE&Language=zh_cn',wnoc)[0]==403,'language write still needs session cookie')
        check(req('POST','/goform/goform_set_cmd_process','goformId=SET_WEB_LANGUAGE&Language=zh_cn',wr)[0]==200,'language write exempt from AD')
        check(req('POST','/goform/goform_set_cmd_process','goformId=LOGOUT',wnoc)[0]==200,'authorized logout stays available without cookie or AD')
        check(req('POST','/goform/goform_set_cmd_process','goformId=A|SET_NV&AD='+ad,wr)[0]==403,'piped goformId rejected')
        big='goformId=APN_PROC_EX&'+('&'.join(f'f{i}={"x"*60}' for i in range(60)))+'&AD='+ad
        check(len(big)>2048 and len(big)<4096,'large write fixture')
        check(req('POST','/goform/goform_set_cmd_process',big,wr)[0]==200,'large write within new cap forwards')
        print('PASS: static files, token, Host/Origin, path traversal, removed APIs, cookie forwarding and goform allowlist')
    finally:
        if server.poll() is None: server.terminate(); server.wait(timeout=5)
        upstream.shutdown()
