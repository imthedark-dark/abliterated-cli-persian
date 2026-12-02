#!/usr/bin/env python3
"""Run the extracted package without any MSYS2 runtime directories on PATH."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

build = Path(sys.argv[1]).resolve()
destination = build / 'آزمایش فارسی'
with zipfile.ZipFile(build / 'abliterated-cli-persian-windows-x64.zip') as archive:
    if archive.testzip() is not None:
        raise RuntimeError('Invalid ZIP CRC')
    archive.extractall(destination)
package = destination / 'abliterated-cli-persian'
manifest = (package / 'SHA256SUMS.txt').read_text(encoding='utf-8').splitlines()
for line in manifest:
    expected, name = line.split('  ', 1)
    if hashlib.sha256((package / name).read_bytes()).hexdigest() != expected:
        raise RuntimeError(f'Package checksum mismatch: {name}')
environment = os.environ.copy()
system = Path(environment.get('SystemRoot', 'C:/Windows'))
environment['PATH'] = str(system / 'System32') + ';' + str(system)
profile = destination / 'isolated-profile'
for name in ('APPDATA', 'LOCALAPPDATA', 'USERPROFILE'):
    path = profile / name
    path.mkdir(parents=True, exist_ok=True)
    environment[name] = str(path)
environment['HOME'] = environment['USERPROFILE']
for name, args in (
    ('shared_i18n_tests', ['Vazirmatn-Regular.ttf', 'packaged-shared.ppm']),
    ('shared_ui_tests', ['Vazirmatn-Regular.ttf', 'packaged-ui.ppm']),
    ('windows_i18n_tests', ['packaged-persian.ppm']),
):
    executable = package / (name + '.exe')
    shutil.copy2(build / executable.name, executable)
    result = subprocess.run([str(executable), *args], cwd=package, env=environment,
                            capture_output=True, text=True, timeout=90)
    (build / (name + '-packaged.log')).write_text(result.stdout + result.stderr, encoding='utf-8')
    print(result.stdout, end='')
    if result.returncode:
        print(result.stderr)
        raise RuntimeError(f'{name} failed with exit code {result.returncode}')
result = subprocess.run([str(package / 'abliterated.exe'), '--frames', '5'],
                        cwd=package, env=environment, capture_output=True, timeout=30)
if result.returncode:
    raise RuntimeError(f'Packaged application smoke failed: {result.returncode}')
report = {'zip_crc': 'pass', 'sha256_files_verified': len(manifest),
          'persian_directory': True, 'msys2_on_path': False,
          'shared_tests': 'pass', 'native_system_input': 'pass',
          'real_application_frames': 5, 'real_application_exit_code': result.returncode}
(build / 'package-verification.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps(report))
