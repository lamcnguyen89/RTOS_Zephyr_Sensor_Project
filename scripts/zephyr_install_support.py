#!/usr/bin/env python3
"""APT source inspection and serial verification for Zephyr_RTOS_Install.sh."""

import argparse
from pathlib import Path
import re
import shlex
import sys
import time


def apt_components(suite, root=Path('/etc/apt')):
    """Return components from enabled binary sources, in either APT format."""
    components = set()
    files = [root / 'sources.list', *sorted((root / 'sources.list.d').glob('*.list')),
             *sorted((root / 'sources.list.d').glob('*.sources'))]
    for path in files:
        if not path.is_file():
            continue
        text = path.read_text()
        if path.suffix != '.sources':
            for line in text.splitlines():
                line = line.split('#', 1)[0].strip()
                line = re.sub(r'^deb\s+\[[^]]*\]\s+', 'deb ', line)
                fields = shlex.split(line)
                if len(fields) >= 4 and fields[0] == 'deb' and fields[2] == suite:
                    components.update(fields[3:])
            continue
        # deb822 fields can continue on indented lines; comments are ignored.
        fields = {}
        key = None
        for line in [*text.splitlines(), '']:
            if line.lstrip().startswith('#'):
                continue
            if not line.strip():
                if (fields.get('enabled', 'yes').lower() != 'no'
                        and 'deb' in fields.get('types', '').split()
                        and suite in fields.get('suites', '').split()):
                    components.update(fields.get('components', '').split())
                fields, key = {}, None
            elif line[0].isspace() and key:
                fields[key] += ' ' + line.strip()
            elif ':' in line:
                key, value = line.split(':', 1)
                key = key.lower()
                fields[key] = value.strip()
    return sorted(components)


def select_port(ports):
    # Silicon Labs CP2102/CP210x USB UART as specified for the Inland board.
    matches = [p.device for p in ports if p.vid == 0x10C4 and p.pid == 0xEA60]
    if len(matches) != 1:
        available = ', '.join(p.device for p in ports) or 'none'
        raise RuntimeError(f'Expected one CP210x adapter, found {len(matches)}. '
                           f'Available ports: {available}. Use --port DEVICE.')
    return matches[0]


def verify(port, timeout, log_path):
    import serial

    # Open with GPIO0 released, pulse EN, then capture the new boot's output.
    connection = serial.Serial(port=None, baudrate=115200, timeout=0.2,
                               xonxoff=False, rtscts=False, dsrdtr=False,
                               exclusive=True)
    connection.dtr = False
    connection.rts = False
    connection.port = port
    with connection:
        connection.rts = True
        time.sleep(0.1)
        connection.reset_input_buffer()
        connection.rts = False
        deadline = time.monotonic() + timeout
        captured = b''
        with Path(log_path).open('wb') as output:
            while time.monotonic() < deadline:
                chunk = connection.read(1024)
                if not chunk:
                    continue
                output.write(chunk)
                output.flush()
                print(chunk.decode('utf-8', errors='replace'), end='', flush=True)
                captured = (captured + chunk)[-65536:]
                if (b'Booting Zephyr OS' in captured
                        and b'Hello World! esp32_devkitc' in captured):
                    return
    raise RuntimeError(f'No Zephyr boot banner and ESP32 Hello World within {timeout}s. '
                       f'Press EN/RESET with BOOT released on retry. Serial log: {log_path}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    sub.add_parser('apt-components').add_argument('suite')
    sub.add_parser('detect-port')
    monitor = sub.add_parser('verify')
    monitor.add_argument('port')
    monitor.add_argument('timeout', type=int)
    monitor.add_argument('log_path')
    args = parser.parse_args()
    try:
        if args.command == 'apt-components':
            print(' '.join(apt_components(args.suite)))
        elif args.command == 'detect-port':
            from serial.tools import list_ports
            print(select_port(list(list_ports.comports())))
        else:
            verify(args.port, args.timeout, args.log_path)
    except (OSError, RuntimeError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
