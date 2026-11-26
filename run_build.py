"""Configure + build FBX2Spine with CMake + Ninja + MSVC cl.exe.

Why this script exists: MSBuild.exe may crash (0xC0000005) when spawned from
some automated / agent environments, so the VS generator cannot be used there.
This script bypasses MSBuild entirely: it sets up the MSVC environment manually
(the way vcvars64.bat would) and drives CMake with the Ninja generator.

Usage (from any directory):
    python run_build.py                 # build FBX2Spine_CLI
    python run_build.py FBX2Spine_GUI   # build the GUI
    python run_build.py FBX2Spine_CLI FBX2Spine_GUI

Environment variables (all optional):
    FBX_SDK_ROOT   FBX SDK install dir (otherwise CMake auto-detects, see CMakeLists.txt)
    VSINSTALLDIR   Visual Studio install dir (otherwise located through vswhere)
    FBX2SPINE_BUILD_DIR  build directory (default: <repo>/build_ninja)
"""
import os
import subprocess
import sys

SRC = os.path.dirname(os.path.abspath(__file__))
BUILD = os.environ.get('FBX2SPINE_BUILD_DIR') or os.path.join(SRC, 'build_ninja')

VSWHERE = os.path.join(
    os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
    'Microsoft Visual Studio', 'Installer', 'vswhere.exe')


def find_visual_studio():
    """Return the newest VS installation that has the C++ toolset, or None."""
    if os.environ.get('VSINSTALLDIR') and os.path.isdir(
            os.path.join(os.environ['VSINSTALLDIR'], 'VC', 'Tools', 'MSVC')):
        return os.environ['VSINSTALLDIR']
    if not os.path.exists(VSWHERE):
        return None
    try:
        out = subprocess.run(
            [VSWHERE, '-latest', '-products', '*', '-requires',
             'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
             '-property', 'installationPath'],
            capture_output=True, text=True, timeout=60).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return None
    return out.splitlines()[0] if out else None


def newest_version_dir(parent, must_contain=None):
    """Newest 'A.B.C.D'-style sub-directory of `parent`."""
    if not os.path.isdir(parent):
        return None
    def version_key(name):
        return tuple(int(p) if p.isdigit() else 0 for p in name.split('.'))
    candidates = [d for d in os.listdir(parent)
                  if os.path.isdir(os.path.join(parent, d))]
    if must_contain:
        candidates = [d for d in candidates if os.path.isdir(os.path.join(parent, d, must_contain))]
    return max(candidates, key=version_key) if candidates else None


def make_env():
    vs = find_visual_studio()
    if not vs:
        sys.exit('Visual Studio with the "Desktop development with C++" workload was not found. '
                 'Set VSINSTALLDIR to your VS install directory.')
    msvc_ver = newest_version_dir(os.path.join(vs, 'VC', 'Tools', 'MSVC'))
    if not msvc_ver:
        sys.exit('MSVC toolset not found under %s' % vs)
    msvc = os.path.join(vs, 'VC', 'Tools', 'MSVC', msvc_ver)

    kits = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                        'Windows Kits', '10')
    sdk_ver = newest_version_dir(os.path.join(kits, 'Include'), must_contain='ucrt')
    if not sdk_ver:
        sys.exit('Windows 10/11 SDK not found under %s' % kits)

    ninja = os.path.join(vs, 'Common7', 'IDE', 'CommonExtensions', 'Microsoft', 'CMake', 'Ninja', 'ninja.exe')
    if not os.path.exists(ninja):
        ninja = 'ninja'  # fall back to PATH

    env = dict(os.environ)
    path_add = [
        os.path.join(msvc, 'bin', 'Hostx64', 'x64'),
        os.path.join(kits, 'bin', sdk_ver, 'x64'),
        os.path.join(vs, 'Common7', 'IDE'),
    ]
    env['PATH'] = ';'.join(path_add) + ';' + env.get('PATH', '')
    env['INCLUDE'] = ';'.join([
        os.path.join(msvc, 'include'),
        os.path.join(kits, 'Include', sdk_ver, 'ucrt'),
        os.path.join(kits, 'Include', sdk_ver, 'um'),
        os.path.join(kits, 'Include', sdk_ver, 'shared'),
        os.path.join(kits, 'Include', sdk_ver, 'winrt'),
    ])
    env['LIB'] = ';'.join([
        os.path.join(msvc, 'lib', 'x64'),
        os.path.join(kits, 'Lib', sdk_ver, 'ucrt', 'x64'),
        os.path.join(kits, 'Lib', sdk_ver, 'um', 'x64'),
    ])
    env['LIBPATH'] = env['LIB']
    return env, ninja


def run(args, env):
    print('+', ' '.join(args[:6]), '...', flush=True)
    r = subprocess.run(args, capture_output=True, timeout=3600, env=env)
    out = (r.stdout or b'').decode('gbk', errors='replace')
    err = (r.stderr or b'').decode('gbk', errors='replace')
    print('rc:', r.returncode, flush=True)
    print(out[-4000:], flush=True)
    if r.returncode != 0:
        print('STDERR:', err[-4000:], flush=True)
    return r.returncode


def main():
    targets = sys.argv[1:] or ['FBX2Spine_CLI']
    env, ninja = make_env()

    if not os.path.exists(os.path.join(BUILD, 'build.ninja')):
        configure = ['cmake', '-G', 'Ninja', f'-DCMAKE_MAKE_PROGRAM={ninja}',
                     '-DCMAKE_BUILD_TYPE=Release', '-S', SRC, '-B', BUILD]
        if os.environ.get('FBX_SDK_ROOT'):
            configure.append('-DFBX_SDK_ROOT=' + os.environ['FBX_SDK_ROOT'])
        rc = run(configure, env)
        if rc != 0:
            sys.exit(rc)

    rc = run(['cmake', '--build', BUILD, '--config', 'Release', '--target'] + targets, env)
    sys.exit(rc)


if __name__ == '__main__':
    main()
