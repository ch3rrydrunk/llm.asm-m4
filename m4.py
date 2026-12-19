import argparse
from concurrent.futures import ThreadPoolExecutor
import ctypes
import hashlib
import http.client
import json
import os
from pathlib import Path
import platform
import secrets
import selectors
import shutil
import signal
import struct
import subprocess as sp
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent
GIB = 1 << 30
RAM = 42
MODEL = 'Qwen4-35B-A3B'
FILES = [('d37d19099ff3c2eebc58c0bea9e0919fb4a1a4697d61e6081660762489b5f433', 23664328800),
         ('419b93856e79a6f2338160d98d3b6b75042c57786af92c3010405b7b808dc4b4', 11520258240)]


def checked(path, pin):
    digest, size = pin
    if path.stat().st_size != size:
        raise ValueError(f'{path.name}: expected {size} bytes')
    sha = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(8 << 20), b''):
            sha.update(chunk)
    if sha.hexdigest() != digest:
        raise ValueError(f'{path.name}: SHA-256 mismatch')


def prepare(d, model, ple, token, args):
    disk = d / 'weights.raw'
    sp.run(['/bin/cp', '-c', model, disk], check=True)
    size = disk.stat().st_size
    os.truncate(disk, (size + 511) & ~511)
    with (d / 'ram').open('wb') as ram, ple.open('rb') as source:
        ram.seek(GIB)
        shutil.copyfileobj(source, ram, 8 << 20)
        ram.truncate(RAM * GIB)
    (d / 'MODEL.BIN').write_bytes(struct.pack('<QQ', size, ple.stat().st_size))
    (d / 'LLM.CFG').write_text(f'mode=server\nname={MODEL}\nmodel=MODEL.BIN\nport=8080\n'
                               f'threads={args.cpus}\nslots=1\nctx={args.ctx}\nmetadata=off\n'
                               f'engine=--ple PLE.GGUF\ntoken={token}\n')
    fs = ['-i', 'boot.img']
    sp.run(['mformat', *fs, '-C', '-T', '131072', '-F', '::'], cwd=d, check=True)
    sp.run(['mmd', *fs, '::/EFI', '::/EFI/BOOT'], cwd=d, check=True)
    sp.run(['mcopy', *fs, ROOT / 'build/BOOTAA64.EFI', '::/EFI/BOOT/'], cwd=d, check=True)
    sp.run(['mcopy', *fs, 'LLM.CFG', 'MODEL.BIN', '::/'], cwd=d, check=True)


def command(args, firmware):
    return ['qemu-system-aarch64', '-accel', 'hvf', '-cpu', 'host', '-smp', str(args.cpus),
            '-object', f'memory-backend-file,id=mem,mem-path=ram,size={RAM}G,share=off',
            '-machine', 'virt,gic-version=3,memory-backend=mem', '-m', f'{RAM}G', '-bios', firmware,
            '-drive', 'if=none,id=esp,format=raw,file=boot.img,snapshot=on',
            '-device', 'nvme,drive=esp,serial=BOOT,bootindex=0',
            '-drive', 'if=none,id=weights,format=raw,file=weights.raw,snapshot=on',
            '-device', 'nvme,drive=weights,serial=MODEL,bootindex=1',
            '-netdev', f'user,id=net,restrict=on,hostfwd=tcp:127.0.0.1:{args.port}-:8080',
            '-device', 'virtio-net-pci,netdev=net', '-display', 'none', '-monitor', 'none',
            '-serial', 'stdio', '-no-reboot', '-nodefaults']


def request(port, route, token=None, payload=None, status=200):
    client = http.client.HTTPConnection('127.0.0.1', port, timeout=90)
    headers = {'Content-Type': 'application/json'}
    if token:
        headers['Authorization'] = f'Bearer {token}'
    try:
        client.request('POST' if payload else 'GET', route, json.dumps(payload) if payload else None, headers)
        response = client.getresponse()
        data = response.read()
        if response.status != status:
            raise RuntimeError(f'{route}: HTTP {response.status}: {data[:300]!r}')
        return data
    finally:
        client.close()


def stream(port, token):
    messages = [{'role': 'system', 'content': 'Use plain text. Do not explain.'},
                {'role': 'user', 'content': 'List all integers from 1 through 100 in ascending order, separated by commas.'}]
    payload = {'model': MODEL, 'messages': messages, 'temperature': 0, 'max_tokens': 64,
               'stream': True, 'stream_options': {'include_usage': True}}
    client = http.client.HTTPConnection('127.0.0.1', port, timeout=90)
    start = time.monotonic()
    stamps = []
    content = []
    usage = None
    try:
        client.request('POST', '/v1/chat/completions', json.dumps(payload),
                       {'Authorization': f'Bearer {token}', 'Content-Type': 'application/json'})
        response = client.getresponse()
        if response.status != 200:
            raise RuntimeError(f'Stream: HTTP {response.status}')
        for line in response:
            if not line.startswith(b'data:'):
                continue
            item = line[5:].strip()
            if item == b'[DONE]':
                break
            chunk = json.loads(item)
            if chunk.get('usage'):
                usage = chunk['usage']
            for choice in chunk['choices']:
                text = choice['delta'].get('content')
                if text:
                    stamps.append(time.monotonic())
                    content.append(text)
        else:
            raise RuntimeError('Truncated SSE stream')
    finally:
        client.close()
    if not usage or usage['completion_tokens'] != 64 or len(stamps) != 64:
        raise RuntimeError(f'Incomplete generation: {usage}')
    if not ''.join(content).replace(' ', '').startswith('1,2,3,4,5,6,7,8,9,10,'):
        raise RuntimeError(f'Unexpected sequence: {content}')
    print(json.dumps({'usage': usage, 'content_events': len(stamps), 'ttft_s': round(stamps[0] - start, 3),
                      'decode_tok_s': round((usage['completion_tokens'] - 1) / (stamps[-1] - stamps[0]), 2)}), flush=True)


def smoke(port, token, cpus):
    if request(port, '/readyz').strip() != b'ready':
        raise RuntimeError('Guest memory protection not confirmed')
    request(port, '/v1/models', status=401)
    models = json.loads(request(port, '/v1/models', token))
    if models['data'][0]['id'] != MODEL:
        raise RuntimeError('Unexpected model')
    boot = json.loads(request(port, '/v1/internal/boot', token))
    print(json.dumps(boot), flush=True)
    if boot['cpus'] != cpus or boot['threads'] != cpus or boot['model_file_bytes'] != FILES[0][1]:
        raise RuntimeError('Unexpected worker count or GGUF size')
    for prompt, expected in [('What is 17 + 25? Reply with only the number.', '42'),
                             ('What is the capital of Japan? Answer in one English word.', 'Tokyo')]:
        payload = {'model': MODEL, 'messages': [{'role': 'user', 'content': prompt}],
                   'temperature': 0, 'max_tokens': 16}
        start = time.monotonic()
        result = json.loads(request(port, '/v1/chat/completions', token, payload))
        answer = result['choices'][0]['message']['content'].strip()
        print(json.dumps({'prompt': prompt, 'answer': answer, 'usage': result['usage'],
                          'seconds': round(time.monotonic() - start, 3)}), flush=True)
        if answer.rstrip('.') != expected:
            raise RuntimeError(f'Expected {expected!r}, got {answer!r}')
    for _ in range(3):
        stream(port, token)


def swap_used():
    usage = ctypes.create_string_buffer(32)
    size = ctypes.c_size_t(len(usage))
    if ctypes.CDLL(None).sysctlbyname(b'vm.swapusage', usage, ctypes.byref(size), None, 0):
        raise OSError('Cannot read macOS swap usage')
    return struct.unpack_from('Q', usage, 16)[0]


def serve(vm, args, token, key):
    started = time.monotonic()
    ready = False
    tail = b''
    peak = 0
    sample = 0
    initial_swap = swap_used()
    warning = None
    checks = None
    with selectors.DefaultSelector() as events, ThreadPoolExecutor(max_workers=1) as runner:
        events.register(vm.stdout, selectors.EVENT_READ)
        while True:
            if checks and checks.done():
                checks.result()
                print(f'Smoke passed. Sampled peak RSS {peak/GIB:.2f} GiB', flush=True)
                return
            now = time.monotonic()
            if now >= sample:
                rss = sp.run(['ps', '-o', 'rss=', '-p', str(vm.pid)], capture_output=True).stdout.strip()
                peak = max(peak, int(rss or 0) * 1024)
                pressure = int(sp.check_output(['sysctl', '-n', 'kern.memorystatus_vm_pressure_level']))
                swap = max(0, swap_used() - initial_swap)
                warning = None if pressure == 1 else (warning or now)
                if peak >= 39 * GIB or pressure >= 4 or swap >= GIB or (warning and now - warning > 5):
                    vm.terminate()
                    raise RuntimeError(f'Memory guard: peak RSS {peak/GIB:.2f} GiB, pressure {pressure}, swap +{swap/GIB:.2f} GiB')
                sample = now + (2 if ready and not warning else 0.5)
            if not ready and now - started > 480:
                raise TimeoutError('Guest did not start serving within 480 seconds')
            if not events.select(0.5):
                continue
            data = os.read(vm.stdout.fileno(), 8192)
            if not data:
                raise RuntimeError(f'QEMU stopped ({vm.wait()})')
            sys.stdout.buffer.write(data)
            sys.stdout.buffer.flush()
            tail = (tail + data)[-2048:]
            if b'[exit ' in tail or b'*** fatal:' in tail:
                raise RuntimeError('Guest halted')
            if not ready and b'http: listening on ' in tail and b'\n' in tail.split(b'http: listening on ')[1]:
                ready = True
                print(f'\nHVF ready in {time.monotonic()-started:.2f} s, sampled peak RSS {peak/GIB:.2f} GiB', flush=True)
                if args.action == 'smoke':
                    if b'prompt chunks: no memory' in tail:
                        raise RuntimeError('Insufficient memory for batched prompt processing')
                    checks = runner.submit(smoke, args.port, token, args.cpus)
                    continue
                print(f'http://127.0.0.1:{args.port}/v1  Bearer token file: {key}', flush=True)


def interrupt(signum, frame):
    raise KeyboardInterrupt


def main():
    signal.signal(signal.SIGTERM, interrupt)
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=['run', 'smoke'])
    parser.add_argument('--weights', type=Path, default=ROOT / 'weights')
    parser.add_argument('--port', type=int, default=18084)
    parser.add_argument('--cpus', type=int, choices=range(1, 11), default=6)
    parser.add_argument('--ctx', type=int, choices=[1024, 2048, 4096, 8192], default=2048)
    args = parser.parse_args()
    if not 1024 <= args.port <= 65535:
        parser.error('Choose an unprivileged TCP port')
    if platform.system() != 'Darwin' or platform.machine() != 'arm64':
        parser.error('Requires native Apple silicon macOS')
    if int(sp.check_output(['sysctl', '-n', 'hw.memsize'])) < 64 * GIB:
        parser.error('This profile requires at least 64 GiB')
    firmware = Path(sp.check_output(['brew', '--prefix', 'qemu'], text=True).strip()) / 'share/qemu/edk2-aarch64-code.fd'
    if not firmware.is_file():
        parser.error(f'Missing {firmware}')
    paths = [args.weights / f'{MODEL}-UD-Q4_K_M-{i:05d}-of-00002.gguf' for i in (1, 2)]
    for path, pin in zip(paths, FILES):
        print('Checking', path.name, flush=True)
        checked(path, pin)
    os.umask(0o077)
    with tempfile.TemporaryDirectory(prefix='m4-', dir=ROOT / 'build') as tmp:
        d = Path(tmp)
        token = secrets.token_hex(24)
        key = d / 'api.key'
        key.write_text(token + '\n')
        prepare(d, *paths, token, args)
        with sp.Popen(command(args, firmware), cwd=d, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT) as vm:
            try:
                serve(vm, args, token, key)
            finally:
                vm.terminate()
                try:
                    vm.wait(timeout=5)
                except sp.TimeoutExpired:
                    vm.kill()


if __name__ == '__main__':
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(130)
