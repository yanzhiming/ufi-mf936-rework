#!/usr/bin/env python3
"""Firmware capability gates and AD requirements, using a host-only harness."""
from pathlib import Path
import subprocess
import tempfile

SERVICE = Path(__file__).resolve().parent.parent
source = (SERVICE / 'ss-api.c').resolve()
at_sms = (SERVICE / 'at_sms.c').resolve()
with tempfile.TemporaryDirectory() as tmp:
    harness = Path(tmp) / 'policy.c'
    harness.write_text('#define main service_main\n#include "' + str(source) + '"\n#undef main\n'
        '#include <stdio.h>\nint main(int argc,char **argv){char id[64];if(argc!=2)return 2;return allowed_write(argv[1],id,sizeof id)?0:1;}\n')
    for enabled in (False, True):
        binary = Path(tmp) / ('enabled' if enabled else 'disabled')
        cmd = ['cc', '-std=c99', '-O2']
        if enabled: cmd += ['-DSS_API_L2_MESSAGING=1', '-DSS_API_L2_STORAGE=1', '-DSS_API_L2_HARDWARE=1']
        subprocess.run(cmd + [str(harness), str(at_sms), '-o', str(binary)], check=True)
        for name in ('SEND_SMS', 'HTTPSHARE_NEW', 'SAVE_TSW'):
            request = f'goformId={name}&AD=' + 'a'*64
            assert (subprocess.run([str(binary), request]).returncode == 0) == enabled, name
            assert subprocess.run([str(binary), f'goformId={name}']).returncode != 0
        assert subprocess.run([str(binary), 'goformId=SET_NV&AD=' + 'a'*64]).returncode != 0
print('PASS: L2 capability gates, AD, and unlisted actions')
