#!/usr/bin/env python3
"""Compile the actual native light producer and exact GL-free executor.

The probe substitutes only the guest heap mapping and command-record sink;
no native game, renderer, stage or GPU is launched.
"""
import hashlib
from pathlib import Path
import subprocess
import tempfile
import os

ROOT = Path(__file__).resolve().parents[1]


def segment(s, start, end):
    lo = s.index(start)
    return s[lo:s.index(end, lo)]


def main():
    fl = (ROOT / 'native/render/fraglight.c').read_text(encoding='utf-8')
    code = '\n'.join((
        segment(fl, 'ROp fraglight_op(', '/* ================================================================== execution state'),
        segment(fl, 'typedef struct {\n    uint8_t diffuse[3]', '/* the logical state a draw sees'),
        segment(fl, 'void fraglight_exec(', '/* ================================================================== uniforms'),
    ))
    print('fl_eye_executor_sha256=' + hashlib.sha256(code.encode()).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory(prefix='dvr-eye-light-') as tmp:
        d = Path(tmp)
        (d / 'fl_eye_exact.inc').write_text(code, encoding='utf-8')
        exe = d / 'probe'
        subprocess.run(['clang-19', '-m32', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-parameter', '-ffunction-sections', '-fdata-sections',
                        '-Wl,--gc-sections', '-I' + str(d), '-Inative/render',
                        'native/sdk/light.c', 'tools/dvr_eye_light_exec_probe.c', '-lm', '-o', str(exe)],
                       cwd=ROOT, check=True, timeout=60)
        for mode in ('0', '1'):
            env = dict(os.environ, ALBW_DVR_EYE_LIGHT_EXACT=mode)
            subprocess.run([str(exe), mode], cwd=ROOT, env=env, check=True, timeout=60)


if __name__ == '__main__':
    main()
