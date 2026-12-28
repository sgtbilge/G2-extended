#!/usr/bin/env python3
"""tools/firmware/g2emupgo.py without a compiler, a firmware or a build: --help, the refusal of a compiler that is not
Clang, and the commands of a dry run. That the profile it makes is any good is not tested here: it needs Clavia's
firmware and a quiet computer."""
import contextlib
import importlib.util
import io
import os
import subprocess
import sys

SCRIPT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'tools', 'firmware', 'g2emupgo.py')


def run(*args):
    return subprocess.run([sys.executable, '-B', SCRIPT, *args], capture_output=True, text=True)


def main():
    r = run('--help')
    assert r.returncode == 0 and '--fw' in r.stdout, r.stdout + r.stderr

    # Python's own --version does not say clang: a compiler that is not
    r = run('--fw', 'none.dmg', '--cxx', sys.executable, '--dry-run')
    assert r.returncode != 0 and 'Clang' in r.stderr, r.stdout + r.stderr

    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location('g2emupgo', SCRIPT)
    pgo = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(pgo)
    pgo.compiler_version = lambda cxx: 'Apple clang version 17.0.0'
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        assert pgo.main(['--fw', 'none.dmg', '--build', 'b', '--dry-run']) == 0
    text = out.getvalue()
    for want in ('-DG2_EMU_PGO=GENERATE', '--expansion off', '--expansion on', '--threads 3', '--realtime', 'merge',
                 '-DG2_EMU_PGO=USE', '-DG2_EMU_PGO_PROFILE='):
        assert want in text, f'{want!r} not in the dry run:\n{text}'


if __name__ == '__main__':
    main()
