"""Offline installer checks; no system changes, downloads, or hardware access."""

import contextlib
import hashlib
import types
import io
import os
from pathlib import Path
import subprocess
import shutil
import tarfile
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
INSTALLER = SCRIPTS / 'Zephyr_RTOS_Install.sh'
SCRIPT = INSTALLER.read_text()
BASH = (shutil.which('bash') if os.name != 'nt'
        else r'C:/Program Files/Git/bin/bash.exe')
support = types.ModuleType('support')
# Test the exact Python embedded in the installer, without running installation.
embedded = SCRIPT.split("<<'PYTHON_SUPPORT'\n", 1)[1].split('\nPYTHON_SUPPORT', 1)[0]
exec(compile(embedded, str(INSTALLER), 'exec'), support.__dict__)


class SourceTests(unittest.TestCase):
    def test_enabled_binary_sources_only(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'sources.list.d').mkdir()
            (root / 'sources.list').write_text(
                '# deb http://mirror jammy-updates multiverse\n'
                'deb-src http://mirror jammy-updates restricted\n'
                'deb [arch=amd64 signed-by=/key] http://mirror jammy-updates main\n')
            (root / 'sources.list.d' / 'ubuntu.sources').write_text(
                'Types: deb deb-src\nURIs: http://mirror\n'
                'Suites: jammy\n jammy-updates\nComponents: universe\n\n'
                'Types: deb\nSuites: jammy-updates\nComponents: restricted\nEnabled: no\n')
            self.assertEqual(support.apt_components('jammy-updates', root), ['main', 'universe'])
            self.assertEqual(support.apt_components('noble-updates', root), [])


class PortTests(unittest.TestCase):
    def test_unique_matching_adapter(self):
        ports = [SimpleNamespace(device='/dev/ttyUSB1', vid=0x10C4, pid=0xEA60),
                 SimpleNamespace(device='/dev/ttyACM0', vid=1, pid=2)]
        self.assertEqual(support.select_port(ports), '/dev/ttyUSB1')

    def test_missing_or_ambiguous_adapter(self):
        with self.assertRaises(RuntimeError):
            support.select_port([])
        adapter = SimpleNamespace(device='/dev/ttyUSB0', vid=0x10C4, pid=0xEA60)
        with self.assertRaises(RuntimeError):
            support.select_port([adapter, adapter])


class FakeSerial:
    def __init__(self, chunks):
        self.chunks = iter(chunks)
        self.closed = False
        self.buffer_cleared = False

    def __enter__(self):
        assert self.port == '/dev/test'
        assert self.dtr is False and self.rts is False
        return self

    def __exit__(self, *args):
        self.closed = True

    def reset_input_buffer(self):
        self.buffer_cleared = True

    def read(self, size):
        return next(self.chunks, b'')


class SerialTests(unittest.TestCase):
    def run_capture(self, chunks, should_succeed):
        connection = FakeSerial(chunks)
        serial_module = SimpleNamespace(Serial=lambda **kwargs: connection)
        clock = iter(range(100))
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / 'serial.log'
            with (patch.dict(sys.modules, serial=serial_module),
                  patch.object(support.time, 'sleep'),
                  patch.object(support.time, 'monotonic', side_effect=lambda: next(clock)),
                  contextlib.redirect_stdout(io.StringIO())):
                if should_succeed:
                    support.verify('/dev/test', 10, log)
                else:
                    with self.assertRaisesRegex(RuntimeError, 'No Zephyr boot banner'):
                        support.verify('/dev/test', 10, log)
            self.assertEqual(log.read_bytes(), b''.join(chunks))
        self.assertTrue(connection.closed)
        self.assertTrue(connection.buffer_cleared)
        self.assertFalse(connection.rts)

    def test_fragmented_success_and_non_utf8_rom_output(self):
        self.run_capture([b'\xffBooting Zephyr OS v4.2.0\nHello Wor',
                          b'ld! esp32_devkitc/esp32/procpu\n'], True)

    def test_empty_timeout(self):
        self.run_capture([], False)

    def test_wrong_board_is_not_success(self):
        self.run_capture([b'Booting Zephyr OS\nHello World! other_board\n'], False)

    def test_missing_boot_banner_is_not_success(self):
        self.run_capture([b'Hello World! esp32_devkitc\n'], False)



class BlobRetryTests(unittest.TestCase):
    def run_fetch(self, failures=0, failure_status=65, interrupt_sleep=False):
        # Execute the actual download loop with fake west/sleep shell functions.
        function = SCRIPT.split('fetch_blobs() (', 1)[1].split('\n)\n', 1)[0]
        harness = """set -Eeuo pipefail
ZEPHYR_BASE=.
attempts=0
west() {
    attempts=$((attempts + 1))
    printf 'FETCH %s\\n' "$attempts"
    if ((attempts <= FAILURES)); then return "$FAILURE_STATUS"; fi
}
sleep() {
    printf 'WAIT %s\\n' "$1"
    if ((INTERRUPT_SLEEP)); then kill -INT "$BASHPID"; fi
}
fetch_blobs() (
""" + function + '\n)\nfetch_blobs\n'
        env = dict(os.environ, FAILURES=str(failures), FAILURE_STATUS=str(failure_status),
                   INTERRUPT_SLEEP=str(int(interrupt_sleep)))
        return subprocess.run([BASH, '-c', harness], env=env, capture_output=True,
                              text=True, timeout=10)

    def test_retries_beyond_old_limit_with_capped_delay(self):
        result = self.run_fetch(failures=35)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(result.stdout.count('FETCH '), 36)
        waits = [int(line.split()[1]) for line in result.stdout.splitlines()
                 if line.startswith('WAIT ')]
        self.assertEqual(waits, [2, 4, 8, 16] + [30] * 31)

    def test_success_needs_no_retry(self):
        result = self.run_fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.count('FETCH '), 1)
        self.assertNotIn('WAIT ', result.stdout)

    def test_cancelled_fetch_does_not_retry(self):
        for status in [130, 143]:
            with self.subTest(status=status):
                result = self.run_fetch(failures=1, failure_status=status)
                self.assertEqual(result.returncode, status, result.stderr)
                self.assertEqual(result.stdout.count('FETCH '), 1)
                self.assertNotIn('WAIT ', result.stdout)

    def test_ctrl_c_during_retry_wait_stops(self):
        result = self.run_fetch(failures=35, interrupt_sleep=True)
        self.assertEqual(result.returncode, 130, result.stderr)
        self.assertEqual(result.stdout.count('FETCH '), 1)

class CommandLineTests(unittest.TestCase):
    def invoke(self, *args):
        return subprocess.run([BASH, str(INSTALLER), *args],
                              capture_output=True, text=True)

    def test_source_env_only_without_installation(self):
        with tempfile.TemporaryDirectory() as directory:
            scripts = Path(directory) / 'project with spaces' / 'scripts'
            scripts.mkdir(parents=True)
            installer = scripts / INSTALLER.name
            shutil.copy2(INSTALLER, installer)
            result = subprocess.run([BASH, '-c',
                'flags=$-; source "$1" --env || exit; '
                '[[ "$ZEPHYR_BASE" == "$ZEPHYR_PROJECT_ROOT/zephyr" ]] || exit 1; '
                '[[ -d "$TMPDIR" && "$-" == "$flags" ]] || exit 1; '
                'printf "Environment ready\\n"', 'bash', installer.as_posix()],
                capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(result.stdout, 'Environment ready\n')
            self.assertFalse((scripts.parent / 'install-logs').exists())

    def test_help(self):
        result = self.invoke('--help')
        self.assertEqual(result.returncode, 0)
        self.assertIn('--build-only', result.stdout)

    def test_invalid_arguments_fail_before_installation(self):
        for args in [('--port',), ('--timeout', '0'), ('--timeout', '601'),
                     ('--timeout', 'abc'), ('--unknown',)]:
            with self.subTest(args=args):
                result = self.invoke(*args)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('ERROR:', result.stderr)
                self.assertNotIn('Ubuntu packages', result.stdout)


@unittest.skipIf(os.name == 'nt' or getattr(os, 'geteuid', lambda: 0)() == 0,
                     'Requires a non-root Linux host')
class WorkflowTests(unittest.TestCase):
    """Exercise shell sequencing with disposable tools; never invoke real west/pip."""

    def run_workflow(self, *options, flash_size='4MB', verify_status='0', build_status='0', blob_failures='0'):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            workspace = root / 'workspace'
            bin_dir = root / 'bin'
            bin_dir.mkdir()
            for relative in ['.west', '.venv/bin', 'zephyr', 'scripts', 'zephyr-sdk-0.17.2', 'app']:
                (workspace / relative).mkdir(parents=True, exist_ok=True)
            for script in ['Zephyr_RTOS_Install.sh']:
                shutil.copy2(SCRIPTS / script, workspace / 'scripts' / script)
            shutil.copy2(SCRIPTS.parent / 'requirements-esp32.txt', workspace)
            shutil.copy2(SCRIPTS.parent / 'app/wifi.conf.example', workspace / 'app')
            sdk = workspace / 'zephyr-sdk-0.17.2'
            (sdk / 'sdk_version').write_text('0.17.2')
            (sdk / '.project-setup-complete').touch()
            compiler = sdk / 'xtensa-espressif_esp32_zephyr-elf/bin/xtensa-espressif_esp32_zephyr-elf-gcc'
            compiler.parent.mkdir(parents=True)
            compiler.write_text('#!/bin/sh\nexit 0\n')
            compiler.chmod(0o755)
            (workspace / '.venv/bin/activate').write_text('# Test environment already on PATH\n')
            dispatcher = bin_dir / 'dispatcher'
            dispatcher.write_text('''#!/usr/bin/python3
import os, pathlib, sys
tool = pathlib.Path(sys.argv[0]).name
args = sys.argv[1:]
with open(os.environ['TEST_CALLS'], 'a') as log:
    log.write(tool + ' ' + ' '.join(args) + '\\n')
if tool == 'git':
    if 'rev-parse' in args:
        print('same-commit')
elif tool == 'west':
    if args[:2] == ['config', 'manifest.path']:
        print('zephyr')
    elif args[:2] == ['blobs', 'fetch']:
        counter = pathlib.Path(os.environ['TEST_CALLS'] + '.blob-attempts')
        attempt = int(counter.read_text()) + 1 if counter.exists() else 1
        counter.write_text(str(attempt))
        if attempt <= int(os.environ['TEST_BLOB_FAILURES']):
            sys.exit(65)
    elif args[0] == 'build':
        if int(os.environ['TEST_BUILD_STATUS']):
            sys.exit(int(os.environ['TEST_BUILD_STATUS']))
        build = pathlib.Path(args[args.index('-d') + 1]) / 'zephyr'
        build.mkdir(parents=True)
        (build / 'zephyr.bin').write_bytes(b'test-firmware')
elif tool in ('python', 'python3'):
    if args[:4] == ['-m', 'pip', 'install', '-r']:
        requirements = pathlib.Path(args[4]).read_text()
        assert 'esptool==4.8.1' in requirements
        assert 'pyserial==3.5' in requirements
        pathlib.Path(os.environ['TEST_CALLS'] + '.esp32-installed').touch()
    elif args[:2] == ['-c', 'import serial, esptool']:
        assert pathlib.Path(os.environ['TEST_CALLS'] + '.esp32-installed').exists()
    elif args[:3] == ['-m', 'esptool', 'version']:
        print('4.8.1')
    elif args[:2] == ['-m', 'esptool']:
        print('Detected flash size: ' + os.environ['TEST_FLASH_SIZE'])
    elif len(args) > 1 and args[1] == 'verify':
        sys.exit(int(os.environ['TEST_VERIFY_STATUS']))
    else:
        os.execv(sys.executable, [sys.executable, *args])
elif tool == 'cmake':
    print('cmake version 3.22.1')
elif tool == 'dtc':
    print('Version: DTC 1.6.1')
elif tool == 'sleep':
    pass
else:
    raise RuntimeError('Unexpected test command: ' + tool)
''')
            dispatcher.chmod(0o755)
            for name in ['git', 'west', 'python', 'python3', 'cmake', 'dtc', 'sleep']:
                (bin_dir / name).symlink_to(dispatcher)
            (workspace / '.venv/bin/python').symlink_to(dispatcher)
            calls = root / 'calls'
            env = dict(os.environ, PATH=f'{bin_dir}:{os.environ["PATH"]}',
                       TEST_CALLS=str(calls), TEST_FLASH_SIZE=flash_size,
                       TEST_VERIFY_STATUS=verify_status, TEST_BUILD_STATUS=build_status,
                       TEST_BLOB_FAILURES=blob_failures)
            result = subprocess.run(
                [BASH, str(workspace / 'scripts/Zephyr_RTOS_Install.sh'),
                 '--skip-system-packages',
                 '--port', '/dev/null', *options],
                env=env, capture_output=True, text=True)
            return result, calls.read_text()

    def test_build_only_does_not_touch_board(self):
        result, calls = self.run_workflow('--build-only')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertNotIn('west flash', calls)
        self.assertNotIn('flash_id', calls)
        self.assertNotIn('SUCCESS:', result.stdout)

    def test_full_sequence(self):
        result, calls = self.run_workflow()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertLess(calls.index('-m esptool'), calls.index('west flash'))
        self.assertLess(calls.index('west flash'), calls.index(' verify '))
        self.assertIn('SUCCESS:', result.stdout)
        self.assertLess(calls.index('-m pip install -r'), calls.index('-c import serial, esptool'))
        self.assertNotIn('zephyr-export', calls)
        self.assertNotIn('west sdk', calls)
        self.assertIn('/workspace/build/esp32-hello', calls)

    def test_wrong_flash_capacity_prevents_flash(self):
        result, calls = self.run_workflow(flash_size='2MB')
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn('west flash', calls)
        self.assertNotIn('SUCCESS:', result.stdout)

    def test_verification_failure_is_not_success(self):
        result, calls = self.run_workflow(verify_status='1')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('west flash', calls)
        self.assertNotIn('SUCCESS:', result.stdout)

    def test_build_failure_prevents_flash(self):
        result, calls = self.run_workflow(build_status='1')
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn('west flash', calls)
        self.assertNotIn('SUCCESS:', result.stdout)

    def test_blob_retry_recovers(self):
        result, calls = self.run_workflow(blob_failures='2')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(calls.count('west blobs fetch hal_espressif'), 3)
        self.assertIn('sleep 2\n', calls)
        self.assertIn('sleep 4\n', calls)
        self.assertIn('SUCCESS:', result.stdout)

    def test_blob_retry_has_no_attempt_limit(self):
        result, calls = self.run_workflow(blob_failures='35')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(calls.count('west blobs fetch hal_espressif'), 36)
        self.assertEqual(calls.count('sleep 30\n'), 31)
        self.assertIn('SUCCESS:', result.stdout)


@unittest.skipIf(os.name == 'nt', 'SDK fixtures require Linux tools and symlinks')
class LocalSdkTests(unittest.TestCase):
    def check_install(self, corrupt=False):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            project = root / 'project'
            scripts = project / 'scripts'
            scripts.mkdir(parents=True)
            for name in ['Zephyr_RTOS_Install.sh']:
                shutil.copy2(SCRIPTS / name, scripts / name)
            fixtures = root / 'fixtures'
            fixtures.mkdir()
            sdk_name = 'zephyr-sdk-0.17.2'
            sdk_source = fixtures / sdk_name
            sdk_source.mkdir()
            (sdk_source / 'sdk_version').write_text('0.17.2')
            setup = sdk_source / 'setup.sh'
            setup.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > "$ZEPHYR_SDK_INSTALL_DIR/setup-args"\n')
            setup.chmod(0o755)
            host = os.uname().machine
            sdk_archive = fixtures / f'{sdk_name}_linux-{host}_minimal.tar.xz'
            with tarfile.open(sdk_archive, 'w:xz') as archive:
                archive.add(sdk_source, arcname=sdk_name)
            toolchain = 'xtensa-espressif_esp32_zephyr-elf'
            compiler = fixtures / toolchain / 'bin' / f'{toolchain}-gcc'
            compiler.parent.mkdir(parents=True)
            compiler.write_text('#!/bin/sh\nexit 0\n')
            compiler.chmod(0o755)
            toolchain_archive = fixtures / f'toolchain_linux-{host}_{toolchain}.tar.xz'
            with tarfile.open(toolchain_archive, 'w:xz') as archive:
                archive.add(fixtures / toolchain, arcname=toolchain)
            checksums = ''.join(f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n'
                                for p in [sdk_archive, toolchain_archive])
            (fixtures / 'sha256.sum').write_text(checksums)
            if corrupt:
                toolchain_archive.write_bytes(b'corrupt download')
            bin_dir = root / 'bin'
            bin_dir.mkdir()
            wget = bin_dir / 'wget'
            wget.write_text('''#!/usr/bin/python3
import os, pathlib, shutil, sys
args = sys.argv[1:]
assert '--no-hsts' in args
shutil.copyfile(pathlib.Path(os.environ['SDK_FIXTURES']) / args[-1].rsplit('/', 1)[-1],
                args[args.index('-O') + 1])
''')
            wget.chmod(0o755)
            env = dict(os.environ, PATH=f'{bin_dir}:{os.environ["PATH"]}',
                       SDK_FIXTURES=str(fixtures), ZEPHYR_SDK_INSTALL_DIR='/outside/sdk',
                       XDG_CACHE_HOME='/outside/cache')
            # Run the embedded SDK function without host or installation checks.
            definitions = SCRIPT.split('SCRIPT_DIR=', 1)[0]
            # BASH_SOURCE needs an actual script path for environment discovery.
            harness = scripts / 'sdk-test.sh'
            harness.write_text(definitions + '\nsetup_environment\ninstall_sdk\n')
            command = [BASH, str(harness)]
            result = subprocess.run(command, cwd=root, env=env, capture_output=True, text=True)
            sdk = project / sdk_name
            if corrupt:
                self.assertNotEqual(result.returncode, 0)
                self.assertFalse(sdk.exists())
                return
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertTrue((sdk / '.project-setup-complete').exists())
            self.assertEqual((sdk / 'setup-args').read_text().splitlines(), ['-t', toolchain, '-h'])
            self.assertTrue((project / '.cache/sdk-downloads' / sdk_archive.name).exists())
            # Reruns must work offline with an already-installed project SDK.
            wget.write_text('#!/bin/sh\nexit 99\n')
            result = subprocess.run(command, cwd=root, env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_local_sdk_install_and_offline_reuse(self):
        self.check_install()

    def test_checksum_failure_prevents_extraction(self):
        self.check_install(corrupt=True)

    def test_generated_paths_are_ignored(self):
        project = SCRIPTS.parent
        paths = ['zephyr/west.yml', 'modules/example/file', 'bootloader/mcuboot/file',
                 'tools/example/file', '.west/config', '.venv/pyvenv.cfg',
                 'zephyr-sdk-0.17.2/sdk_version', '.cache/tmp/file',
                 'build/esp32-hello/file', 'install-logs/file']
        result = subprocess.run(['git', '-c', f'safe.directory={project.as_posix()}', 'check-ignore', '--no-index', *paths],
                                cwd=project, capture_output=True, text=True)
        self.assertEqual(set(result.stdout.splitlines()), set(paths))


if __name__ == '__main__':
    unittest.main()
