#!/usr/bin/env python3
"""Assemble a release directory without credentials or device writes.

Shadowsocks has been removed from the project (2026-11-02): a release now
contains only the management UI, the control service and its boot helpers.
"""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess

here = Path(__file__).resolve().parent
project = here.parents[1]   # scripts/deploy -> 仓库根
parser = argparse.ArgumentParser()
parser.add_argument('--output', type=Path, required=True, help='new, nonexistent output directory')
parser.add_argument('--cc', default=str(project / 'build-artifacts/toolchains/scripts/zig-cc'))
parser.add_argument('--api', type=Path, help='control service binary (defaults to src/control-service/ss-api-arm)')
args = parser.parse_args()
out = args.output.resolve()
if out.exists():
    parser.error('output already exists')
ui = project / 'src/frontend-vite/dist'   # npm run build 产物
api = args.api.resolve() if args.api else project / 'src/control-service/ss-api-arm'
for src in (ui / 'index.html', api):
    if not src.is_file():
        parser.error(f'missing build artifact: {src}')
out.mkdir(parents=True)
try:
    (out / 'bin').mkdir()
    shutil.copytree(ui, out / 'www', symlinks=True)
    shutil.copy2(api, out / 'bin/ss-api')
    shutil.copy2(api, out / 'bin/ss-sms-api')
    for name in ('activate', 'manage', 'sms-manage', 'sms-launch', 'local-dns', 'boot'):
        shutil.copy2(here / f'{name}.sh', out / f'bin/{name}.sh')
    shutil.copy2(here / 'agent-control.sh', out / 'bin/agent-control.sh')
    for name in ('switch-release', 'pid-match', 'ip-ready', 'daemon-runner'):
        subprocess.run([args.cc, '-static', '-Os', '-Wall', '-Wextra', '-o',
                        str(out / 'bin' / name), str(here / f'{name}.c')], check=True)
    lines = []
    for path in sorted(out.rglob('*')):
        if path.is_symlink():
            raise ValueError(f'symlink not allowed in build: {path}')
        if not path.is_file():
            continue
        rel = path.relative_to(out).as_posix()
        if not re.fullmatch(r'[A-Za-z0-9_./-]+', rel) or '..' in Path(rel).parts:
            raise ValueError(f'unsafe release filename: {rel}')
        lines.append(f'{hashlib.md5(path.read_bytes()).hexdigest()}  {rel}\n')
    (out / 'MANIFEST.md5').write_text(''.join(lines), encoding='ascii')
    print(f'Release assembled: {out}')
except BaseException:
    shutil.rmtree(out)
    raise
