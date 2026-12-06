"""Exercise deploy_all orchestration in Bash with every hardware/build operation replaced by a stub."""
import os
import ntpath
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


def find_bash():
    if os.name == 'nt':
        for variable in ('ProgramFiles', 'ProgramW6432', 'LOCALAPPDATA'):
            candidate = Path(os.environ.get(variable, '')) / 'Git/bin/bash.exe'
            if candidate.is_file():
                return str(candidate)
    return shutil.which('bash')


class KspRunningTest(unittest.TestCase):
    """ci's pgrep_ksp on native Linux/macOS: a match is running, no match is closed, anything else dies (2026-12-06)."""

    def run_check(self, pgrep_body):
        bash = find_bash()
        if bash is None or os.name == 'nt':
            self.skipTest('needs a POSIX bash with a fake pgrep on PATH')
        ci = (ROOT / 'ci').read_text(encoding='utf-8')
        helper = re.search(r'^pgrep_ksp\(\) \{\n.*?^\}', ci, re.M | re.S)
        self.assertIsNotNone(helper)
        with tempfile.TemporaryDirectory() as directory:
            fake_bin = Path(directory)
            if pgrep_body is not None:
                (fake_bin / 'pgrep').write_text('#!/bin/sh\n' + pgrep_body + '\n')
                (fake_bin / 'pgrep').chmod(0o755)
            script = ('die() { printf "%s\\n" "$*" >&2; exit 9; }\n' + helper.group() +
                      '\nif pgrep_ksp; then echo running; else echo closed; fi\n')
            env = dict(os.environ, PATH=str(fake_bin))
            return subprocess.run([bash, '--noprofile', '--norc', '-c', script], env=env,
                                  capture_output=True, text=True, timeout=10)

    def test_match_and_no_match(self):
        self.assertEqual(self.run_check('exit 0').stdout.strip(), 'running')
        self.assertEqual(self.run_check('exit 1').stdout.strip(), 'closed')

    def test_missing_or_failing_pgrep_fails_closed(self):
        for body in (None, 'exit 2', 'exit 3'):
            with self.subTest(pgrep=body):
                result = self.run_check(body)
                self.assertEqual(result.returncode, 9, result.stdout + result.stderr)
                self.assertIn('cannot check KSP', result.stderr)


class DeployAllTest(unittest.TestCase):
    def test_wdt_metadata_override_preserves_sources_and_compile_options(self):
        ci = (ROOT / 'ci').read_text(encoding='utf-8')
        helper = re.search(r'^compile_sketch\(\) \{\n.*?^\}', ci, re.M | re.S)
        self.assertIsNotNone(helper)
        for architectures in ('renesas', 'renesas_uno', 'renesas,renesas_uno'):
            with self.subTest(architectures=architectures), tempfile.TemporaryDirectory(prefix='wdt test ') as directory:
                root = Path(directory)
                library = root / 'platform/1.6.0/libraries/WDT'
                (library / 'src').mkdir(parents=True)
                metadata = 'name=WDT\r\narchitectures=' + architectures + '\r\n'
                (library / 'library.properties').write_bytes(metadata.encode())
                (library / 'src/WDT.cpp').write_bytes(b'original watchdog implementation\n')
                script = '''set -euo pipefail
is_windows() { return 1; }
die() { printf '%s\\n' "$*" >&2; exit 1; }
fake_cli() {
  if [ "${2:-}" = --show-properties=unexpanded ]; then
    printf 'runtime.platform.path=%s\\n' "$PLATFORM"
  else printf '%s\\n' "$@" > "$TRACE"; fi
}
'''
                script += helper.group() + '\ncompile_sketch fake_cli --optimize-for-debug --build-path "build path"\n'
                env = dict(os.environ, FQBN='arduino:renesas_uno:unor4wifi', SKETCH='sketch path',
                           BUILD=(root / 'build').as_posix(), PLATFORM=(root / 'platform/1.6.0').as_posix(),
                           TRACE=(root / 'trace').as_posix())
                result = subprocess.run([find_bash(), '--noprofile', '--norc', '-c', script],
                                        env=env, capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)
                args = (root / 'trace').read_text().splitlines()
                self.assertEqual(args[-4:], ['--optimize-for-debug', '--build-path', 'build path', 'sketch path'])
                self.assertEqual('--library' in args, architectures == 'renesas')
                self.assertEqual((library / 'library.properties').read_bytes(), metadata.encode())
                if architectures == 'renesas':
                    override = root / 'build/wdt-compat/1.6.0/WDT'
                    self.assertIn('architectures=renesas,renesas_uno', (override / 'library.properties').read_text())
                    self.assertEqual((override / 'src/WDT.cpp').read_bytes(), (library / 'src/WDT.cpp').read_bytes())

    def test_pi_krpc_endpoint_prefers_override_then_kept_name_then_deployer_name(self):
        """deploy_hmi's endpoint for ~/dev/run/ksphmi/env: names survive IP changes and deploys from the Mac (user)."""
        ci = (ROOT / 'ci').read_text(encoding='utf-8')
        helper = re.search(r'^hmi_pc_address\(\) \{\n.*?^\}', ci, re.M | re.S)
        self.assertIsNotNone(helper)
        script = '''set -euo pipefail
die() { printf 'DIE %s\\n' "$*"; exit 3; }
hostname() { printf '%s\\n' "$DEPLOYER"; }
hmi_ssh_client() { echo fake_ssh; }
fake_ssh() { printf '%s\\n' "$SSH_FROM"; }
hmi_ssh() {
  case "$1" in
    *KSPHMI_KRPC_ADDRESS*) printf '%s' "$CURRENT" ;;
    *getent*) [ "$RESOLVES" = 1 ] ;;
  esac
}
''' + helper.group() + '\nhmi_pc_address\n'
        cases = [  # override, current env, deployer, ssh source (-4), Pi resolves deployer.local -> expected
            ('192.168.9.9', 'Alan-TR.local', 'Mac', '192.168.0.138', '1', '192.168.9.9'),
            ('', 'Alan-TR.local', 'Alans-MacBook-Air.local', '192.168.0.138', '1', 'Alan-TR.local'),
            ('', 'Alan-TR.local', 'Alan-TR', '192.168.0.152', '0', 'Alan-TR.local'),
            ('', '192.168.0.152', 'Alan-TR', '192.168.0.152', '1', 'Alan-TR.local'),
            ('', '', 'Alan-TR', '192.168.0.152', '1', 'Alan-TR.local'),
            ('', 'fe80::1%eth0', 'Alan-TR', '192.168.0.152', '0', '192.168.0.152'),
            ('', '', 'Alan-TR', '192.168.0.152', '0', '192.168.0.152'),
        ]
        for override, current, deployer, source, resolves, expected in cases:
            with self.subTest(current=current, deployer=deployer, resolves=resolves):
                env = dict(os.environ, HMI_KRPC_ADDRESS=override, CURRENT=current, DEPLOYER=deployer,
                           SSH_FROM=source, RESOLVES=resolves, HMI_HOST='ksphmi')
                result = subprocess.run([find_bash(), '--noprofile', '--norc', '-c', script],
                                        env=env, capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual(result.stdout.strip(), expected)
        env = dict(os.environ, HMI_KRPC_ADDRESS='', CURRENT='', DEPLOYER='Alan-TR', SSH_FROM='fe80::2%eth0',
                   RESOLVES='0', HMI_HOST='ksphmi')
        result = subprocess.run([find_bash(), '--noprofile', '--norc', '-c', script],
                                env=env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 3, result.stdout)  # never an IPv6 endpoint for the IPv4-only HMI

    def test_reference_assembly_path_is_clean_with_empty_and_warm_cache(self):
        ci = (ROOT / 'ci').read_text(encoding='utf-8')
        helper = re.search(r'^ensure_refassemblies\(\) \{\n.*?^\}', ci, re.M | re.S)
        self.assertIsNotNone(helper)
        for windows in (0, 1):
            with self.subTest(windows=windows), tempfile.TemporaryDirectory(prefix='ksp refs ') as directory:
                script = '''set -euo pipefail
log() { printf '==> %s\\n' "$*"; }
is_windows() { [ "$FAKE_WINDOWS" = 1 ]; }
pwd() {
  if [ "${1:-}" = -W ]; then printf '%s\\n' 'C:/test refs/build/.NETFramework/v3.5';
  else command pwd; fi
}
curl() { printf 'fake archive' > "$3"; }
unzip() { mkdir -p "$REFASM_DIR/build/.NETFramework/v3.5"; touch "$REFASM_DIR/build/.NETFramework/v3.5/mscorlib.dll"; }
'''
                script += helper.group() + '\nrefs="$(ensure_refassemblies)"\nprintf "%s\\n" "$refs"\n'
                env = dict(os.environ, REFASM_DIR=Path(directory).as_posix(), REFASM_VERSION='test', FAKE_WINDOWS=str(windows))
                for cold in (True, False):
                    result = subprocess.run([find_bash(), '--noprofile', '--norc', '-c', script],
                                            env=env, capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(len(result.stdout.splitlines()), 1, result.stdout)
                    path = result.stdout.strip()
                    self.assertTrue(ntpath.isabs(path) if windows else os.path.isabs(path), path)
                    self.assertNotIn('==>', path)
                    self.assertEqual('Downloading .NET 3.5' in result.stderr, cold)

    def test_hmi_reference_assembly_path_is_clean_with_empty_and_warm_cache(self):
        ci = (ROOT / 'ci').read_text(encoding='utf-8')
        helper = re.search(r'^ensure_hmi_refassemblies\(\) \{\n.*?^\}', ci, re.M | re.S)
        self.assertIsNotNone(helper)
        with tempfile.TemporaryDirectory(prefix='ksp refs ') as directory:
            script = '''set -euo pipefail
log() { printf '==> %s\\n' "$*"; }
is_windows() { return 1; }
curl() { printf 'fake archive' > "$3"; }
unzip() { mkdir -p "$HMI_REFASM_DIR/build/.NETFramework/v4.7.1"; touch "$HMI_REFASM_DIR/build/.NETFramework/v4.7.1/mscorlib.dll"; }
'''
            script += helper.group() + '\nrefs="$(ensure_hmi_refassemblies)"\nprintf "%s\\n" "$refs"\n'
            env = dict(os.environ, HMI_REFASM_DIR=Path(directory).as_posix(), REFASM_VERSION='test')
            for cold in (True, False):
                result = subprocess.run([find_bash(), '--noprofile', '--norc', '-c', script],
                                        env=env, capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(len(result.stdout.splitlines()), 1, result.stdout)
                self.assertTrue(result.stdout.strip().endswith('v4.7.1'), result.stdout)
                self.assertEqual('Downloading .NET 4.7.1' in result.stderr, cold)

    def test_hmi_plugin_builds_only_with_krpc_and_against_the_install(self):
        ci = (ROOT / 'ci').read_text(encoding='utf-8')
        helper = re.search(r'^build_KSPSerialIO_Hmi\(\) \{\n.*?^\}', ci, re.M | re.S)
        self.assertIsNotNone(helper)
        # The plugin build always runs it; KSPSerialIO.dll itself never references kRPC.
        build = re.search(r'^build_KSPSerialIO\(\) \{\n.*?^\}', ci, re.M | re.S)
        self.assertIn('build_KSPSerialIO_Hmi', build.group())
        with tempfile.TemporaryDirectory(prefix='ksp install ') as directory:
            ksp = Path(directory)
            script = '''set -euo pipefail
log() { printf '==> %s\\n' "$*"; }
find_kspdir() { [ -n "$FAKE_KSP" ] && printf '%s\\n' "$FAKE_KSP"; }
ensure_hmi_refassemblies() { printf '%s\\n' 'REFS 4.7.1'; }
msbuild() { printf '%s\\n' "$@" > "$TRACE"; }
xbuild() { msbuild "$@"; }
dotnet() { msbuild "$@"; }
'''
            script += helper.group() + '\nbuild_KSPSerialIO_Hmi\n'
            trace = ksp / 'trace.txt'
            base = dict(os.environ, TRACE=trace.as_posix(), CONFIG='Release', HMI_PLUGIN_PROJ='proj.csproj',
                        HMI_PLUGIN_OUT='out')
            for name, fake_ksp, krpc, built in (('no install', '', False, False), ('no kRPC', ksp.as_posix(), False, False),
                                                 ('kRPC installed', ksp.as_posix(), True, True)):
                with self.subTest(name):
                    if krpc:
                        (ksp / 'GameData/kRPC').mkdir(parents=True, exist_ok=True)
                        (ksp / 'GameData/kRPC/KRPC.Core.dll').write_bytes(b'')
                    result = subprocess.run([find_bash(), '--noprofile', '--norc', '-c', script],
                                            env=dict(base, FAKE_KSP=fake_ksp), capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(trace.exists(), built, result.stderr)
                    if built:
                        args = trace.read_text().splitlines()
                        self.assertIn('-p:KSPDIR=' + ksp.as_posix(), args)
                        self.assertIn('-p:FrameworkPathOverride=REFS 4.7.1', args)
                    else:
                        self.assertIn('KSPSerialIO.Hmi.dll not built', result.stderr)

    def run_flow(self, **settings):
        bash = find_bash()
        self.assertIsNotNone(bash, 'Bash is required to validate the deployment command')
        ci = (ROOT / 'ci').read_text(encoding='utf-8')
        # Source only the two functions under test: never execute ci's dispatch
        # or load actual install/flash/SSH implementations.
        functions = []
        for name in ('deploy_all', 'hmi_preflight'):
            match = re.search(r'^' + name + r'\(\) \{\n.*?^\}', ci, re.M | re.S)
            self.assertIsNotNone(match, name)
            functions.append(match.group())
        script = '''set -euo pipefail
record() { printf '%s\\n' "$1" >> "$TRACE"; }
log() { :; }
die() { printf '%s\\n' "$*" >&2; exit 1; }
find_kspdir() { printf '%s\\n' fake-ksp; }
ksp_running() { [ "${RUNNING:-0}" = 1 ]; }
find_board_port() { [ "${NO_BOARD:-0}" = 1 ] || printf '%s\\n' SIMPORT; }
hmi_ssh() {
  if [ "$1" = true ]; then
    record pi_reachable
    [ "${PI_OFFLINE:-0}" != 1 ]
    return
  fi
  record pi_packages
  if [ "${MISSING_PACKAGE:-0}" = 1 ]; then printf '%s\\n' 'cmake not installed'; fi
  return 0
}
build_KSPSerialIO() { record build_plugin; }
build_sketch() { record build_sketch; }
deploy_hmi() { record deploy_pi; [ "${PI_BUILD_FAIL:-0}" != 1 ]; }
install_plugin() { record install_plugin; }
upload_sketch() { record flash_board; printf '%s\\n' "$1" > "$BUILD/last_upload_port"; }
run_board_test() { record test_board; }
sleep() { :; }
'''
        script += '\n\n'.join(functions) + '\ndeploy_all\n'
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            trace = folder / 'trace.txt'
            env = dict(os.environ, BUILD=folder.as_posix(), TRACE=trace.as_posix(),
                       HMI_HOST='fake-pi', HMI_APT_PACKAGES='cmake', FQBN='fake-board',
                       ARDUINO_PORT='', NO_TEST='0')
            env.update({k: str(v) for k, v in settings.items()})
            result = subprocess.run([bash, '--noprofile', '--norc', '-c', script], env=env,
                                    capture_output=True, text=True, timeout=10)
            calls = trace.read_text().splitlines() if trace.exists() else []
        return result, calls

    def test_all_three_projects_and_pi_before_hardware_writes(self):
        result, calls = self.run_flow()
        self.assertEqual(result.returncode, 0, result.stderr)
        for call in ('build_plugin', 'build_sketch', 'deploy_pi', 'install_plugin', 'flash_board', 'test_board'):
            self.assertEqual(calls.count(call), 1, calls)
        self.assertLess(calls.index('pi_packages'), calls.index('build_plugin'))
        self.assertLess(calls.index('build_plugin'), calls.index('deploy_pi'))
        self.assertLess(calls.index('build_sketch'), calls.index('deploy_pi'))
        self.assertLess(calls.index('deploy_pi'), calls.index('install_plugin'))
        self.assertLess(calls.index('deploy_pi'), calls.index('flash_board'))

    def test_unreachable_pi_stops_before_build_install_or_flash(self):
        result, calls = self.run_flow(PI_OFFLINE=1)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, ['pi_reachable'])

    def test_missing_pi_dependencies_stop_before_build_install_or_flash(self):
        result, calls = self.run_flow(MISSING_PACKAGE=1)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(calls, ['pi_reachable', 'pi_packages'])

    def test_failed_pi_build_cannot_install_plugin_or_flash_board(self):
        result, calls = self.run_flow(PI_BUILD_FAIL=1)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('deploy_pi', calls)
        self.assertNotIn('install_plugin', calls)
        self.assertNotIn('flash_board', calls)

    def test_no_test_only_skips_board_test(self):
        result, calls = self.run_flow(NO_TEST=1)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('deploy_pi', calls)
        self.assertIn('flash_board', calls)
        self.assertNotIn('test_board', calls)

    def test_game_running_or_board_missing_prevents_deployment(self):
        for settings in ({'RUNNING': 1}, {'NO_BOARD': 1}):
            with self.subTest(settings=settings):
                result, calls = self.run_flow(**settings)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(calls, [])


def ci_functions(*names):
    ci = (ROOT / 'ci').read_text(encoding='utf-8')
    found = []
    for name in names:
        match = re.search(r'^' + name + r'\(\) \{\n.*?^\}', ci, re.M | re.S)
        assert match, name
        found.append(match.group())
    return '\n\n'.join(found) + '\n'


def ci_value(name, last=False):
    """A NAME='...' or NAME="..." assignment at the start of a line in ci (the first, or the last one)."""
    ci = (ROOT / 'ci').read_text(encoding='utf-8')
    found = re.findall(r'^' + name + r"""=(?:'([^']*)'|"([^"]*)")$""", ci, re.M)
    assert found, name
    single, double = found[-1 if last else 0]
    return single or double


def run_bash(script, env, timeout=30):
    return subprocess.run([find_bash(), '--noprofile', '--norc', '-c', script], env=env,
                          capture_output=True, text=True, timeout=timeout)


class CrossDeployTest(unittest.TestCase):
    """deploy_hmi ships cross-built programs (user, 2026-11-17: never build on the Pi), with stubs for SSH and builds."""

    STUBS = '''set -euo pipefail
record() { printf '%s\\n' "$1" >> "$TRACE"; }
log() { printf '==> %s\\n' "$*"; }
die() { printf 'DIE %s\\n' "$*"; exit 1; }
is_windows() { return 1; }
'''

    def test_cross_path_when_toolchain_present_else_on_pi_build(self):
        stubs = self.STUBS + '''hmi_preflight() { record preflight; }
hmi_deploy_lock() { record lock; }
hmi_deploy_unlock() { record unlock; }
hmi_pc_address() { echo 192.0.2.1; }
hmi_cross_available() { [ "$CROSS" = 1 ]; }
build_hmi_pi() { record build_hmi_pi; }
hmi_ship_cross() { record ship_cross; }
hmi_copy_sources() { record copy_sources; }
hmi_build_on_pi() { record build_on_pi; }
hmi_install_service() { record "install $1"; }
hmi_kiosk() { record kiosk; }
'''
        script = stubs + ci_functions('deploy_hmi') + 'deploy_hmi\n'
        for cross, expected, warned in (
                ('1', ['preflight', 'lock', 'build_hmi_pi', 'ship_cross', 'install 192.0.2.1', 'kiosk', 'unlock'], False),
                ('0', ['preflight', 'lock', 'copy_sources', 'build_on_pi', 'install 192.0.2.1', 'kiosk', 'unlock'], True)):
            with self.subTest(cross=cross), tempfile.TemporaryDirectory() as directory:
                trace = Path(directory) / 'trace'
                result = run_bash(script, dict(os.environ, TRACE=trace.as_posix(), CROSS=cross, HMI_HOST='fake-pi',
                                               HMI_CROSS_APT='g++-aarch64-linux-gnu'))
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual(trace.read_text().splitlines(), expected)
                self.assertEqual('WARNING: no aarch64 cross compiler' in result.stdout, warned, result.stdout)

    def test_install_hmi_builds_natively_and_runs_the_pi_steps_locally(self):
        """./ci install_hmi on the Pi (user, 2026-11-19): a native build, then deploy_hmi's steps with HMI_HOST=local."""
        stubs = self.STUBS + '''uname() { case "$1" in -s) echo "$FAKE_OS" ;; -m) echo "$FAKE_ARCH" ;; esac; }
hmi_preflight() { record "preflight $HMI_HOST"; }
hmi_deploy_lock() { record lock; }
hmi_deploy_unlock() { record unlock; }
hmi_pc_address() { echo gamepc.local; }
build_hmi_pi_native() { record native; }
build_hmi_pi() { record build_hmi_pi; }
hmi_ship_cross() { record ship; }
hmi_install_service() { record "install $1"; }
hmi_kiosk() { record kiosk; }
'''
        script = stubs + ci_functions('install_hmi') + 'install_hmi\n'
        for os_name, arch, expected in (
                ('Linux', 'aarch64', ['preflight local', 'lock', 'native', 'ship', 'install gamepc.local', 'kiosk', 'unlock']),
                ('Linux', 'x86_64', []), ('Darwin', 'arm64', [])):
            with self.subTest(arch=arch), tempfile.TemporaryDirectory() as directory:
                trace = Path(directory) / 'trace'
                trace.write_text('')
                result = run_bash(script, dict(os.environ, TRACE=trace.as_posix(), FAKE_OS=os_name, FAKE_ARCH=arch,
                                               HMI_HOST='ksphmi'))
                self.assertEqual(result.returncode == 0, bool(expected), result.stdout + result.stderr)
                self.assertEqual(trace.read_text().splitlines(), expected)

    def test_local_host_runs_the_pi_commands_here(self):
        # The expected home comes from the same bash: Git Bash prints /tmp/... where Python sees C:\...\Temp\...
        script = (self.STUBS + ci_functions('hmi_ssh') +
                  'cd /; (cd "$HOME" && pwd); HMI_HOST=local hmi_ssh "pwd; echo \\$0" </dev/null\n')
        with tempfile.TemporaryDirectory() as directory:
            result = run_bash(script, dict(os.environ, HOME=directory, TRACE=(Path(directory) / 't').as_posix()))
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            home, here = result.stdout.split()[:2]
            self.assertEqual(here, home)

    def ship(self, failing_test='', tui_frame='F1 GLNC F2 INST F10 QUIT', tui_exit=0):
        """Run the real hmi_ship_cross against a fake Pi home (hmi_ssh = a local shell there); ksptui prints
        tui_frame for --dump and exits with tui_exit."""
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        home, hmi, build, bin_dir = root / 'pi', root / 'hmi-cpp', root / 'hmi-cpp-pi', root / 'bin'
        for name in ('CMakeLists.txt', 'config.toml'):
            (hmi / name).parent.mkdir(parents=True, exist_ok=True)
            (hmi / name).write_text('new ' + name, newline='\n')
        for folder in ('cmake', 'include', 'src', 'tests', 'systemd', 'assets', 'web'):
            (hmi / folder).mkdir(parents=True, exist_ok=True)
            (hmi / folder / 'file.txt').write_text('new', newline='\n')
        build.mkdir()
        tests = ['ksphmi_tests', 'ksphmi_render_tests', 'ksptui_tests']
        for name in ['ksphmi'] + tests:
            code = 1 if name == failing_test else 0
            (build / name).write_text('#!/bin/sh\necho ran %s >> "$HOME/ran"\n(nice || true) >> "$HOME/niceness" 2>/dev/null\n'
                                      'exit %d\n' % (name, code), newline='\n')
        (build / 'ksptui').write_text('#!/bin/sh\necho "ran ksptui $*" >> "$HOME/ran"\necho "%s"\nexit %d\n'
                                      % (tui_frame, tui_exit), newline='\n')
        bin_dir.mkdir()
        (bin_dir / 'python3').write_text('#!/bin/sh\necho "python3 $*" >> "$HOME/ran"\n', newline='\n')
        (bin_dir / 'python3').chmod(0o755)  # macOS/Linux skip a non-executable file on PATH (Git Bash does not)
        (home / '.local/share/ksphmi').mkdir(parents=True)
        (home / '.local/bin').mkdir(parents=True)
        (home / '.local/share/ksphmi/config.toml').write_text('old config', newline='\n')
        (home / '.local/bin/ksphmi').write_text('old binary', newline='\n')
        (home / '.local/bin/ksptui').write_text('old tui', newline='\n')
        stubs = self.STUBS + '''hmi_ssh() { HOME="$FAKE_HOME" PATH="$(cd "$FAKE_BIN" && pwd):$PATH" bash -c "$1"; }
'''
        script = stubs + ci_functions('hmi_pack_sources', 'hmi_ship_cross', 'hmi_test_and_install') + 'hmi_ship_cross\n'
        env = dict(os.environ, FAKE_HOME=home.as_posix(), FAKE_BIN=bin_dir.as_posix(), HMI_DIR=hmi.as_posix(),
                   HMI_PI_BUILD=build.as_posix(), HMI_PI_TESTS=' '.join(tests), HMI_HOST='fake-pi',
                   HMI_PI_PROGRAMS=ci_value('HMI_PI_PROGRAMS'), HMI_PI_YIELD=ci_value('HMI_PI_YIELD'),
                   HMI_TUI_SMOKE=ci_value('HMI_TUI_SMOKE'), TRACE=(root / 'trace').as_posix())
        return run_bash(script, env), home / '.local'

    def test_binaries_staged_then_swapped_only_after_tests_pass(self):
        result, pi = self.ship()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        ran = (pi.parent / 'ran').read_text().splitlines()
        self.assertEqual(ran[:3], ['ran ksphmi_tests', 'ran ksphmi_render_tests', 'ran ksptui_tests'])
        self.assertIn('ran ksptui --demo --dump 80x24 --log /dev/null', ran)  # no terminal: --dump
        self.assertIn('@@ksptui ok', result.stdout)
        self.assertIn('python3 -B tests/test_setup_kiosk.py', ran)  # the fake, never this machine's python3
        self.assertIn('python3 tests/test_screenshots.py', ' '.join(ran).replace('-B ', ''))
        self.assertIn('ran ksphmi', (pi / 'bin/ksphmi').read_text())
        self.assertEqual((pi / 'bin/ksphmi.prev').read_text(), 'old binary')
        self.assertIn('ran ksptui', (pi / 'bin/ksptui').read_text())
        self.assertEqual((pi / 'bin/ksptui.prev').read_text(), 'old tui')
        self.assertFalse((pi / 'bin/ksptui_tests').exists())
        self.assertFalse((pi / 'share/ksphmi/build').exists())  # test programs are not installed
        self.assertEqual((pi / 'share/ksphmi/config.toml').read_text(), 'new config.toml')
        self.assertTrue((pi / 'share/ksphmi/systemd/file.txt').is_file())
        self.assertFalse((pi / 'share/ksphmi.next').exists())
        self.assertFalse((pi / 'share/ksphmi.old').exists())

    @unittest.skipUnless(shutil.which('renice') and sys.platform.startswith('linux'), 'Linux renice')
    def test_pi_tests_yield_to_the_running_hmi(self):
        # ksphmi has top priority on the Pi (user, 2026-12-05): the deploy's tests run at nice 15 (and idle I/O).
        result, pi = self.ship()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        levels = (pi.parent / 'niceness').read_text().split()
        self.assertEqual(len(levels), 3)
        self.assertTrue(all(int(level) >= 15 for level in levels), levels)

    def test_failed_pi_test_leaves_the_running_hmi_untouched(self):
        result, pi = self.ship(failing_test='ksphmi_render_tests')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('DIE tests failed', result.stdout)
        self.assertEqual((pi / 'bin/ksphmi').read_text(), 'old binary')
        self.assertEqual((pi / 'share/ksphmi/config.toml').read_text(), 'old config')
        self.assertFalse((pi / 'bin/ksphmi.prev').exists())
        self.assertTrue((pi / 'share/ksphmi.next/build/ksphmi').is_file())  # kept for inspection

    def test_failed_ksptui_check_leaves_both_installed_programs_untouched(self):
        for kwargs, words in (({'failing_test': 'ksptui_tests'}, 'DIE tests failed'),
                              ({'tui_exit': 2}, '@@ksptui fail exit 2'),
                              ({'tui_frame': 'garbage'}, '@@ksptui fail no F-key bar')):
            with self.subTest(kwargs=kwargs):
                result, pi = self.ship(**kwargs)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(words, result.stdout)
                self.assertIn('DIE tests failed', result.stdout)
                self.assertEqual((pi / 'bin/ksphmi').read_text(), 'old binary')
                self.assertEqual((pi / 'bin/ksptui').read_text(), 'old tui')
                self.assertFalse((pi / 'bin/ksphmi.prev').exists())
                self.assertFalse((pi / 'bin/ksptui.prev').exists())
                self.assertEqual((pi / 'share/ksphmi/config.toml').read_text(), 'old config')

    def test_pi_test_tiers_quick_by_default_full_on_request(self):
        # User 2026-12-06: the full set took too long on the Pi. Quick (default) is a crash guard without the render
        # and golden-frame suites; --full or HMI_PI_FULL=1 (major releases) adds them.
        quick = ci_value('HMI_PI_TESTS_QUICK').split()
        full = ci_value('HMI_PI_TESTS_FULL').replace('$HMI_PI_TESTS_QUICK', ' '.join(quick)).split()
        self.assertNotIn('ksphmi_render_tests', quick)
        self.assertNotIn('ksptui_tests', quick)
        self.assertIn('ksphmi_tests', quick)
        self.assertEqual(full, quick + ['ksphmi_render_tests', 'ksptui_tests'])
        self.assertEqual(ci_value('HMI_PI_TESTS'), '$HMI_PI_TESTS_QUICK')
        script = self.STUBS + ci_functions('hmi_pi_tier') + '''
HMI_PI_TESTS_QUICK=q; HMI_PI_TESTS_FULL=f
unset HMI_PI_FULL; hmi_pi_tier; echo "default=$HMI_PI_TESTS"
unset HMI_PI_FULL; hmi_pi_tier --full; echo "flag=$HMI_PI_TESTS"
HMI_PI_FULL=1; hmi_pi_tier; echo "env=$HMI_PI_TESTS"
unset HMI_PI_FULL; (hmi_pi_tier --bogus) || echo "bogus rejected"
'''
        result = run_bash(script, dict(os.environ))
        for line in ('default=q', 'flag=f', 'env=f', 'bogus rejected'):
            self.assertIn(line, result.stdout, result.stdout + result.stderr)
        # every build path still produces both tiers' programs; the copy to the Pi takes only the chosen tier
        for name in ('build_hmi_pi_here', 'hmi_pi_abi_check'):
            self.assertIn('$HMI_PI_TESTS_FULL', ci_functions(name), name)
        dispatch = (ROOT / 'ci').read_text(encoding='utf-8')
        for target in ('deploy_hmi', 'install_hmi', 'build_hmi_pi'):
            self.assertRegex(dispatch, r'\n  %s\) +shift; hmi_pi_tier "\$@"; %s ;;' % (target, target))

    def test_ksptui_is_no_service_and_every_pi_build_path_ships_it(self):
        ci = (ROOT / 'ci').read_text(encoding='utf-8')
        self.assertEqual(ci_value('HMI_PI_PROGRAMS').split(), ['ksphmi', 'ksptui'])
        self.assertIn('ksptui_tests', ci_value('HMI_PI_TESTS_FULL').split())
        for name in ('build_hmi_pi_here', 'hmi_pi_abi_check', 'build_hmi_pi_native', 'hmi_ship_cross',
                     'hmi_build_on_pi', 'hmi_test_and_install'):
            self.assertIn('$HMI_PI_PROGRAMS', ci_functions(name), name)
        self.assertNotIn('ksptui', ci_functions('hmi_install_service'))  # nothing starts it (rule 11)
        for unit in (ROOT / 'hmi-cpp' / 'systemd').glob('*'):
            self.assertNotIn('ksptui', unit.read_text(encoding='utf-8', errors='replace'), unit.name)
        self.assertNotIn('ksptui', ci.split('HMI_SMOKE_WATCH=', 1)[1].split('HMI_SMOKE_SHOT=', 1)[0])

    def test_sysroot_copied_again_only_when_the_pi_packages_change(self):
        stubs = self.STUBS + '''hmi_ssh() {
  case "$1" in
    *dpkg-query*) printf '%s  -\\n' "$PACKAGES" ;;
    *tar*) record copy; cat >/dev/null ;;
  esac
}
hmi_sysroot_unpack() { record unpack; mkdir -p "$HMI_PI_SYSROOT"; }
'''
        script = stubs + ci_functions('hmi_sysroot_stamp', 'hmi_sysroot') + 'hmi_sysroot "$@"\n'
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'hmi-cpp/cmake').mkdir(parents=True)
            (root / 'hmi-cpp/cmake/pi-sysroot-files.sh').write_text('echo usr/include\n', newline='\n')
            trace = root / 'trace'
            env = dict(os.environ, TRACE=trace.as_posix(), HMI_DIR=(root / 'hmi-cpp').as_posix(),
                       HMI_PI_SYSROOT=(root / 'pi-sysroot').as_posix(), HMI_HOST='fake-pi')
            for packages, extra, copies in (('aaa', [], 1), ('aaa', [], 1), ('bbb', [], 2), ('bbb', ['--force'], 3)):
                result = run_bash(script + '', dict(env, PACKAGES=packages)) if not extra else \
                    subprocess.run([find_bash(), '--noprofile', '--norc', '-c', script, 'ci'] + extra,
                                   env=dict(env, PACKAGES=packages), capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                calls = trace.read_text().splitlines() if trace.exists() else []
                self.assertEqual(calls.count('copy'), copies, (packages, extra, result.stdout))
                self.assertEqual(calls.count('unpack'), copies)
            self.assertIn('packages bbb list', (root / 'pi-sysroot/.stamp').read_text())

    def test_one_deploy_at_a_time_on_the_pi(self):
        stubs = self.STUBS + '''hmi_ssh() { HOME="$FAKE_HOME" bash -c "$1"; }
'''
        script = stubs + ci_functions('hmi_deploy_lock', 'hmi_deploy_unlock')
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory)
            env = dict(os.environ, FAKE_HOME=home.as_posix(), HMI_HOST='fake-pi')
            first = run_bash(script + 'hmi_deploy_lock\necho held\n', env)  # exits while holding: the trap releases
            self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
            self.assertFalse((home / 'dev/run/ksphmi/.deploy.lock').exists())
            (home / 'dev/run/ksphmi/.deploy.lock').mkdir()
            (home / 'dev/run/ksphmi/.deploy.lock/owner').write_text('Mac pid 1\n')
            busy = run_bash(script + 'hmi_deploy_lock\n', env)
            self.assertNotEqual(busy.returncode, 0)
            self.assertIn('another ./ci deploy_hmi is running', busy.stdout)
            self.assertIn('Mac pid 1', busy.stdout)
            self.assertTrue((home / 'dev/run/ksphmi/.deploy.lock').exists())  # never removes another deploy's lock
            old = 1_000_000_000
            os.utime(home / 'dev/run/ksphmi/.deploy.lock', (old, old))
            stale = run_bash(script + 'hmi_deploy_lock\nhmi_deploy_unlock\n', env)
            self.assertEqual(stale.returncode, 0, stale.stdout + stale.stderr)
            self.assertIn('older than 30 minutes', stale.stdout)
            for run in (first, busy, stale):  # stat/date flags must work on GNU and BSD (macOS)
                self.assertNotIn('syntax error', run.stdout + run.stderr)
                self.assertNotIn('illegal option', run.stdout + run.stderr)



sys.path.insert(0, str(ROOT / 'tools'))
import hmi_smoke  # noqa: E402


def journal(*lines, t=1000.0):
    return '\n'.join('%.6f pi ksphmi[42]: 2026-12-05 14:30:22,000 INFO ksphmi: %s' % (t + i * 0.1, line)
                     for i, line in enumerate(lines))


DUAL_START = journal('display touch: connector HDMI-A-1 -> SDL display 0 (connector order, size matches)',
                     'display main: connector HDMI-A-2 -> SDL display 1 (connector order, size matches)',
                     'screen 1920x1080 (SDL KMSDRM / opengl)',
                     'display touch: 1080x1920 rot 90 scale 1.00',
                     'display touch: scene 1080x608 at 0,576 drawn at 1080x608, control strip, scenes 2, idle 10 fps',
                     'screen 2520x1680 (SDL KMSDRM / opengl)',
                     'display main: 1680x2520 rot 90 scale 1.00',
                     'first frame presented: /run/user/1000/ksphmi.ready', t=1001.0)


def facts(*args, **kwargs):
    return hmi_smoke.parse_facts(hmi_smoke_text(facts_lines(*args, **kwargs)))


def hmi_smoke_text(lines):
    return '\r\n'.join(lines)


def facts_lines(journal_text=DUAL_START, active='active', before=0, after=0, signal='sent',
                connectors=('HDMI-A-1 connected 1920x1080', 'HDMI-A-2 connected 2520x1680'),
                shots=('main new 1680 2520 /run/user/1000/ksphmi-shot.png',
                       'touch new 1080 1920 /run/user/1000/ksphmi-shot-touch.png')):
    lines = ['@@since 1000.5', '@@waited 9', '@@active ' + active, '@@nrestarts_before %d' % before,
             '@@nrestarts %d' % after]
    lines += ['@@connector card0-' + c for c in connectors]
    lines += ['@@journal', journal_text, '@@tail', 'last line']
    if signal:
        lines.append('@@signal ' + signal)
    lines += ['@@shot ' + shot for shot in shots]
    return lines


class SmokeTest(unittest.TestCase):
    """tools/hmi_smoke.py: the post-deploy smoke test's verdict from the facts the Pi reports."""

    def levels(self, f):
        return [(level, message) for level, message in hmi_smoke.analyze(f) if level != hmi_smoke.PASS]

    def test_healthy_dual_start_passes(self):
        f = facts()
        self.assertEqual(hmi_smoke.mode(f), 'dual')
        self.assertEqual(self.levels(f), [])
        verdict, text = hmi_smoke.report(f)
        self.assertEqual(verdict, hmi_smoke.PASS)
        self.assertTrue(text.startswith('==> Smoke: PASS (dual'), text)
        self.assertIn('first frame 1.2 s after the start', text)
        self.assertNotIn('ksphmi.prev', text)

    def test_crash_lines_fail(self):
        for line in ('ksphmi.service: Main process exited, code=killed, status=11/SEGV',
                     'ksphmi.service: Main process exited, code=dumped, status=6/ABRT'):
            with self.subTest(line=line):
                text = DUAL_START + '\n1005.000000 pi systemd[878]: ' + line
                f = facts(text)
                self.assertEqual(hmi_smoke.verdict(hmi_smoke.analyze(f)), hmi_smoke.FAIL)
                self.assertTrue(any('crash' in m and 'Main process exited' in m for _, m in self.levels(f)))

    def test_crash_words_in_the_hmi_own_lines_do_not_fail(self):
        f = facts(DUAL_START + '\n' + journal('kRPC status=11/SEGV code=killed (a message)', t=1006.0))
        self.assertEqual(self.levels(f), [])

    def test_systemd_restart_or_inactive_unit_fails(self):
        for kwargs, words in (({'after': 1}, 'restarted ksphmi 1 time'), ({'active': 'failed'}, 'is failed')):
            with self.subTest(kwargs=kwargs):
                f = facts(**kwargs)
                verdict, text = hmi_smoke.report(f, host='ksphmi', tail=30)
                self.assertEqual(verdict, hmi_smoke.FAIL)
                self.assertIn(words, text)
                self.assertIn('last line', text)  # the journal tail
                self.assertIn('ksphmi.prev', text)  # how to roll back, never done
                self.assertIn('dual = "off"', text)
        self.assertEqual([lvl for lvl, _ in self.levels(facts(before=2, after=2))], [hmi_smoke.WARN])

    def test_missing_first_frame_fails(self):
        f = facts(DUAL_START.replace('first frame presented', 'still waiting'))
        self.assertIn((hmi_smoke.FAIL, "no 'first frame presented' within 9 s"), self.levels(f))

    def test_display_size_differs_warns_with_expected_and_got(self):
        # the 2026-12-05 bug: the main panel opened at the touch screen's size
        text = DUAL_START.replace('screen 2520x1680', 'screen 1080x608').replace('main: 1680x2520', 'main: 608x1080')
        f = facts(text, shots=('main new 608 1080 /x/ksphmi-shot.png', 'touch new 1080 1920 /x/ksphmi-shot-touch.png'))
        found = self.levels(f)
        self.assertEqual({lvl for lvl, _ in found}, {hmi_smoke.WARN}, found)
        messages = ' | '.join(m for _, m in found)
        self.assertIn('panel expected 2520x1680 (sysfs mode), got 1080x608', messages)
        self.assertIn('canvas expected 1680x2520 (2520x1680 rot 90), got 608x1080', messages)

    def test_rot_zero_keeps_landscape_and_connector_map_is_used(self):
        text = DUAL_START.replace('touch: 1080x1920 rot 90', 'touch: 1920x1080 rot 0')
        f = facts(text, shots=('main new 1680 2520 /x/ksphmi-shot.png', 'touch new 1920 1080 /x/ksphmi-shot-touch.png'))
        self.assertEqual(self.levels(f), [])
        swapped = text.replace('touch: connector HDMI-A-1', 'touch: connector HDMI-A-2').replace(
            'main: connector HDMI-A-2', 'main: connector HDMI-A-1')
        self.assertTrue(all(lvl == hmi_smoke.WARN for lvl, _ in self.levels(facts(swapped))))
        self.assertTrue(self.levels(facts(swapped)))

    def test_single_display(self):
        text = journal('screen 1920x1080 (SDL KMSDRM / opengl)', 'first frame presented: /run/user/1000/ksphmi.ready')
        one = ('main new 1920 1080 /x/ksphmi-shot.png', 'touch stale 1080 1920 /x/ksphmi-shot-touch.png')
        f = facts(text, connectors=('HDMI-A-1 connected 1920x1080', 'HDMI-A-2 disconnected'), shots=one)
        self.assertEqual(hmi_smoke.mode(f), 'single')
        self.assertEqual(self.levels(f), [])  # an old touch shot from a dual run does not matter
        fb = facts(text.replace('SDL KMSDRM / opengl', 'framebuffer /dev/fb0'), shots=one)
        self.assertEqual([lvl for lvl, _ in self.levels(fb)], [hmi_smoke.WARN])
        small = facts(text.replace('1920x1080', '1280x720'), shots=('main new 1280 720 /x/ksphmi-shot.png',))
        self.assertIn((hmi_smoke.WARN, 'screen on HDMI-A-1: expected 1920x1080 (sysfs mode), got 1280x720'),
                      self.levels(small))

    def test_screenshots_must_be_new_valid_and_of_the_canvas_size(self):
        for shots, level, words in (
                (('main stale 1680 2520 /x/a.png', 'touch new 1080 1920 /x/b.png'), hmi_smoke.FAIL, 'not rewritten'),
                (('main invalid - - /x/a.png', 'touch new 1080 1920 /x/b.png'), hmi_smoke.FAIL, 'not a valid PNG'),
                (('main new 1680 2520 /x/a.png',), hmi_smoke.FAIL, 'ksphmi-shot-touch.png not written'),
                (('main new 1680 2520 /x/a.png', 'touch new 1920 1080 /x/b.png'), hmi_smoke.WARN,
                 'expected 1080x1920, got 1920x1080')):
            with self.subTest(shots=shots):
                found = self.levels(facts(shots=shots))
                self.assertTrue(any(lvl == level and words in m for lvl, m in found), found)
        self.assertEqual(hmi_smoke.verdict(hmi_smoke.analyze(facts(signal='failed'))), hmi_smoke.FAIL)
        self.assertEqual(hmi_smoke.verdict(hmi_smoke.analyze(facts(signal=None))), hmi_smoke.FAIL)

    def test_png_check_on_the_pi(self):
        import struct
        import zlib
        with tempfile.TemporaryDirectory() as directory:
            d = Path(directory)
            mark = d / 'mark'
            mark.write_text('')
            old = 1_000_000_000
            os.utime(mark, (old + 10, old + 10))
            chunk = lambda kind, data: (struct.pack('>I', len(data)) + kind + data +
                                        struct.pack('>I', zlib.crc32(kind + data)))
            png = (hmi_smoke.PNG_SIGNATURE + chunk(b'IHDR', struct.pack('>IIBBBBB', 3, 2, 8, 2, 0, 0, 0)) +
                   chunk(b'IDAT', zlib.compress(b'\0' * 20)) + chunk(b'IEND', b''))
            (d / 'ksphmi-shot.png').write_bytes(png)
            (d / 'ksphmi-shot-touch.png').write_bytes(png[:40])  # cut short: still being written
            lines = hmi_smoke.shot_lines(str(mark), str(d))
            self.assertTrue(lines[0].startswith('@@shot main new 3 2 '), lines)
            self.assertTrue(lines[1].startswith('@@shot touch invalid'), lines)
            os.utime(d / 'ksphmi-shot.png', (old, old))
            (d / 'ksphmi-shot-touch.png').unlink()
            lines = hmi_smoke.shot_lines(str(mark), str(d))
            self.assertTrue(lines[0].startswith('@@shot main stale 3 2 '), lines)
            self.assertTrue(lines[1].startswith('@@shot touch missing'), lines)
            f = hmi_smoke.parse_facts('\n'.join(lines))
            self.assertEqual(f['shots']['main']['size'], (3, 2))
            self.assertTrue(f['shots']['main']['path'].endswith('ksphmi-shot.png'))

    def test_ksptui_check_only_warns(self):
        self.assertEqual(self.levels(facts()), [])  # facts without @@ksptui (older deploys): no line
        ok = hmi_smoke.parse_facts(hmi_smoke_text(facts_lines() + ['@@ksptui ok']))
        self.assertEqual(self.levels(ok), [])
        self.assertIn('ksptui --dump frame', hmi_smoke.report(ok)[1])
        for line, words in (('@@ksptui absent', 'ksptui not installed'),
                            ('@@ksptui fail exit 2: boom', 'ksptui: exit 2: boom')):
            with self.subTest(line=line):
                f = hmi_smoke.parse_facts(hmi_smoke_text(facts_lines() + [line]))
                self.assertEqual(self.levels(f), [(hmi_smoke.WARN, self.levels(f)[0][1])])
                self.assertIn(words, self.levels(f)[0][1])
                self.assertEqual(hmi_smoke.verdict(hmi_smoke.analyze(f)), hmi_smoke.WARN)

    def test_ksptui_smoke_script_on_the_pi(self):
        script = 'set -e\n' + 'T="$PROG"; ' + ci_value('HMI_TUI_SMOKE') + '\n'
        with tempfile.TemporaryDirectory() as directory:
            prog = Path(directory) / 'ksptui'
            for body, expected in (('echo "F1 GLNC F2 INST"', '@@ksptui ok'),
                                   ('echo nothing', '@@ksptui fail no F-key bar in the --dump frame'),
                                   ('echo "bad tty" >&2; exit 3', '@@ksptui fail exit 3: bad tty'),
                                   (None, '@@ksptui absent')):
                with self.subTest(body=body):
                    if body is None:
                        prog.unlink()
                    else:
                        prog.write_text('#!/bin/sh\n' + body + '\n', newline='\n')
                        prog.chmod(0o755)
                    result = run_bash(script, dict(os.environ, PROG=prog.as_posix()))
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stdout.strip(), expected)

    def test_deploy_runs_the_smoke_test_from_the_restart_and_fails_on_fail(self):
        stubs = CrossDeployTest.STUBS + """hmi_ssh() { echo "$RESTART_OUT"; }
hmi_smoke() { record "smoke $*"; return "$SMOKE_RC"; }
"""
        script = stubs + ci_functions('hmi_install_service') + 'hmi_install_service 192.0.2.1\necho finished\n'
        for out, rc, expected, ok in (('@@start 1796502622.814978000 0', 0, 'smoke 1796502622.814978000 0', True),
                                      ('@@start  0', 0, 'smoke ', True),  # no start time: since the process start
                                      ('@@start 1796502622.8 0', 1, 'smoke 1796502622.8 0', False)):
            with self.subTest(out=out, rc=rc), tempfile.TemporaryDirectory() as directory:
                trace = Path(directory) / 'trace'
                result = run_bash(script, dict(os.environ, TRACE=trace.as_posix(), HMI_HOST='fake-pi',
                                               RESTART_OUT=out, SMOKE_RC=str(rc)))
                self.assertEqual([c.rstrip() for c in trace.read_text().splitlines()], [expected.rstrip()])
                self.assertEqual(result.returncode == 0, ok, result.stdout)
                self.assertEqual('finished' in result.stdout, ok)
                if not ok:
                    self.assertIn('DIE post-deploy smoke test failed', result.stdout)


if __name__ == '__main__':
    unittest.main()
