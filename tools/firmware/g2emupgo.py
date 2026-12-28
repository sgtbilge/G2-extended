#!/usr/bin/env python3
"""Profile-guided optimisation of the C++ emulator, on your own computer (re/notes/g2-hardware-and-emulation.md
§3.9.7). Optional: released builds do not have it, since the training run needs Clavia's firmware.

  g2emupgo.py --fw <Nord Modular G2 OS v1.62 Update.dmg> [--patches A.pch2,B.pch2] [--build DIR] [--out FILE]
              [--seconds 3] [--cxx COMPILER] [--profdata-tool LLVM_PROFDATA] [--dry-run]

Configures and builds g2emurun with -DG2_EMU_PGO=GENERATE in a build folder of its own (default build-pgo, ignored by
git), plays the training patches with a chord held (four DSPs with the app's own thread count, eight DSPs with two and
three threads, and one real-time run of each, as the app plays), merges the counts into a .profdata (default
<build>/g2emu.profdata) and prints the cmake line that uses it. Make the profile again after a change to the emulator
or a compiler update. Clang and AppleClang only. --dry-run prints the commands and runs none.
"""
import argparse
import glob
import os
import shlex
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PACK = os.path.join(ROOT, 'bench', 'hardware-pack', 'patches')
# light to heavy: an oscillator, a saw, a filter, FM, a few voices and many
DEFAULT_PATCHES = [os.path.join(PACK, n + '.pch2') for n in (
    'B01 Level Ref', 'B06 Bright Saw', 'B09a Saw Filter', 'B09b FM Phrase', 'B11 Voices Light', 'B13 Voices Heavy')]
CHORD_FOUR = (60, 64, 67)
CHORD_EIGHT = (48, 55, 60, 64, 67, 72, 76)  # the app's computer test (plugin/Source/EmulatedMachine.h)


def compiler_version(cxx):
    try:
        r = subprocess.run([cxx, '--version'], capture_output=True, text=True)
    except OSError:
        return ''
    return r.stdout + r.stderr


def training_runs(emu, fw, patches, seconds):
    def command(patch, expansion, threads, how):
        cmd = [emu, '--fw', fw, '--model', 'g2x', '--expansion', expansion, '--kbd', patch, '--threads', str(threads)]
        cmd += how
        for n in CHORD_EIGHT if expansion == 'on' else CHORD_FOUR:
            cmd += ['--midi', f'{n}@0-{seconds + 1:g}:1']
        # macOS: the scheduling policies an application has, as in g2emubench.py
        return ['taskpolicy', '-a'] + cmd if sys.platform == 'darwin' else cmd

    offline = ['--seconds', f'{seconds:g}']
    runs = [command(p, e, t, offline) for p in patches for e, t in (('off', -1), ('on', 2), ('on', 3))]
    # the Runner, which the app plays through and an off-line run does not: with the heaviest (last) patch
    runs += [command(patches[-1], e, -1, ['--realtime', f'{seconds:g}']) for e in ('off', 'on')]
    return runs


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--fw', required=True, help="your own copy of Clavia's OS 1.62 update .dmg")
    ap.add_argument('--patches', default='', help='comma-separated .pch2 files (default: a spread of the bench pack)')
    ap.add_argument('--build', default=os.path.join(ROOT, 'build-pgo'), help='the instrumented build folder')
    ap.add_argument('--out', help='the profile to write (default <build>/g2emu.profdata)')
    ap.add_argument('--seconds', type=float, default=3, help='emulated seconds per training run')
    ap.add_argument('--cxx', default=os.environ.get('CXX', 'c++'), help='the compiler (default $CXX or c++)')
    ap.add_argument('--profdata-tool', help="llvm-profdata of the compiler's version (default: Xcode's, or on the PATH)")
    ap.add_argument('--dry-run', action='store_true')
    a = ap.parse_args(argv)

    if 'clang' not in compiler_version(a.cxx).lower():
        print(f'g2emupgo: {a.cxx} is not Clang. This works with Clang and AppleClang only (--cxx, or set CXX); '
              'the ordinary build is unaffected.', file=sys.stderr)
        return 1
    fw = os.path.abspath(a.fw)
    build = os.path.abspath(a.build)
    out = os.path.abspath(a.out) if a.out else os.path.join(build, 'g2emu.profdata')
    patches = [os.path.abspath(p) for p in a.patches.split(',') if p] or DEFAULT_PATCHES
    if not a.dry_run:
        for p in [fw] + patches:
            if not os.path.exists(p):
                print(f'g2emupgo: not found: {p}', file=sys.stderr)
                return 1

    def run(cmd, **kw):
        print('+ ' + shlex.join(cmd), flush=True)
        if not a.dry_run:
            subprocess.run(cmd, check=True, **kw)

    if a.profdata_tool:
        profdata = [a.profdata_tool]
    else:
        profdata = ['xcrun', 'llvm-profdata'] if sys.platform == 'darwin' else ['llvm-profdata']
        if not a.dry_run and not shutil.which(profdata[0]):
            print(f'g2emupgo: {profdata[0]} not found (--profdata-tool)', file=sys.stderr)
            return 1

    configure = ['cmake', '-S', ROOT, '-B', build, '-DCMAKE_BUILD_TYPE=Release', f'-DCMAKE_CXX_COMPILER={shutil.which(a.cxx) or a.cxx}',
                 '-DG2_BUILD_EMU=ON', '-DG2_BUILD_PLUGIN=OFF', '-DG2_BUILD_TESTS=OFF', '-DG2_WITH_USB=OFF',
                 '-DG2_EMU_PGO=GENERATE']
    if shutil.which('ninja') and not os.path.exists(os.path.join(build, 'CMakeCache.txt')):
        configure += ['-G', 'Ninja']
    raw = os.path.join(build, 'pgo-raw')
    try:
        run(configure)
        run(['cmake', '--build', build, '--config', 'Release', '--target', 'g2emurun', '--parallel', str(os.cpu_count() or 4)])
        if not a.dry_run:
            shutil.rmtree(raw, ignore_errors=True)  # the counts of an earlier build
            os.makedirs(raw)
        env = dict(os.environ, LLVM_PROFILE_FILE=os.path.join(raw, '%p.profraw'))
        for cmd in training_runs(os.path.join(build, 'emu', 'g2emurun'), fw, patches, a.seconds):
            run(cmd, env=env, stdout=subprocess.DEVNULL)
        if not a.dry_run:
            os.makedirs(os.path.dirname(out), exist_ok=True)
        counts = sorted(glob.glob(os.path.join(raw, '*.profraw'))) or [os.path.join(raw, '*.profraw')]
        run(profdata + ['merge', '-o', out] + counts)
    except (OSError, subprocess.CalledProcessError) as e:
        print(f'g2emupgo: {e}', file=sys.stderr)
        return 1

    use = ['cmake', '-S', ROOT, '-B', os.path.join(ROOT, 'build'), '-DCMAKE_BUILD_TYPE=Release', '-DG2_BUILD_EMU=ON',
           '-DG2_EMU_PGO=USE', f'-DG2_EMU_PGO_PROFILE={out}']
    print(f'\nProfile: {out}\nTo build with it:\n  {shlex.join(use)}\n  cmake --build {shlex.quote(os.path.join(ROOT, "build"))}\n'
          'To go back: configure that folder with -DG2_EMU_PGO=OFF.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
