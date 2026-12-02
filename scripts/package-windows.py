#!/usr/bin/env python3
"""Package the native executable and its complete MSYS2 UCRT64 DLL closure."""
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import zipfile

root = pathlib.Path(__file__).resolve().parents[1]
build = pathlib.Path(sys.argv[1]).resolve()
prefix = pathlib.Path(sys.argv[2]).resolve()
stage = build / 'package' / 'abliterated-cli-persian'
if stage.exists():
    shutil.rmtree(stage)
stage.mkdir(parents=True)
shutil.copy2(build / 'abliterated.exe', stage)
shutil.copytree(root / 'assets', stage / 'assets')
shutil.copy2(root / 'assets/fonts/Vazirmatn-Regular.ttf', stage)
for file in ['README.md', 'WINDOWS.md']:
    shutil.copy2(root / file, stage)
shutil.copytree(root / 'tests', stage / 'source-tests', ignore=shutil.ignore_patterns('__pycache__'))
binaries = {p.name.lower(): p for p in (prefix / 'bin').glob('*.dll')}
pending = [stage / 'abliterated.exe']
seen = set()
while pending:
    binary = pending.pop()
    output = subprocess.check_output([str(prefix / 'bin/objdump.exe'), '-p', str(binary)], text=True)
    for name in re.findall(r'DLL Name:\s+(\S+)', output):
        key = name.lower()
        if key in seen:
            continue
        seen.add(key)
        if key in binaries:
            target = stage / binaries[key].name
            shutil.copy2(binaries[key], target)
            pending.append(target)
        elif not key.startswith(('api-ms-win-', 'ext-ms-win-')):
            import os
            system = pathlib.Path(os.environ.get('SystemRoot', 'C:/Windows')) / 'System32'
            if not (system / name).exists():
                raise RuntimeError(f'Unresolved dependency: {name}')
# Retain distributor-provided licenses for the bundled runtime libraries.
shutil.copytree(prefix / 'share/licenses', stage / 'third-party-licenses')
packages = subprocess.check_output(['pacman', '-Q'], text=True)
(stage / 'build-packages.txt').write_text(packages, encoding='utf-8')
commit = subprocess.check_output(['git', '-C', str(root), 'rev-parse', 'HEAD'], text=True).strip()
(stage / 'build-info.json').write_text(json.dumps({'commit': commit, 'platform': 'Windows x64 UCRT',
    'runtime_dlls': sorted(p.name for p in stage.glob('*.dll'))}, indent=2), encoding='utf-8')
manifest = []
for p in sorted(stage.rglob('*')):
    if p.is_file():
        manifest.append(hashlib.sha256(p.read_bytes()).hexdigest()+'  '+p.relative_to(stage).as_posix())
(stage / 'SHA256SUMS.txt').write_text('\n'.join(manifest)+'\n', encoding='utf-8')
archive = build / 'abliterated-cli-persian-windows-x64.zip'
with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as z:
    for p in stage.rglob('*'):
        if p.is_file():
            z.write(p, p.relative_to(stage.parent))
print(f'Packaged {archive.name}; commit={commit}; DLLs={len(list(stage.glob("*.dll")))}')
