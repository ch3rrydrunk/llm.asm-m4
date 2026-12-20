import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, nullcontext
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
from threading import Barrier
import time

ROOT = Path(__file__).resolve().parent
GIB = 1 << 30
RAM = 44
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
    ssd = args.ple == 'ssd'
    if ssd:
        sp.run(['/bin/cp', '-c', ple, d / 'ple.raw'], check=True)
        os.truncate(d / 'ple.raw', (ple.stat().st_size + 511) & ~511)
    else:
        with (d / 'ram').open('wb') as ram, ple.open('rb') as source:
            ram.seek(GIB)
            shutil.copyfileobj(source, ram, 8 << 20)
            ram.truncate(RAM * GIB)
    flags = (int(ssd) | (args.reuse_prefix << 1) | (args.share_prefix << 2)
             | (args.metal_head << 3) | (args.metal_moe << 4))
    (d / 'MODEL.BIN').write_bytes(struct.pack('<QQQQ', size, ple.stat().st_size, args.mtp, flags))
    (d / 'LLM.CFG').write_text(f'mode=server\nname={MODEL}\nmodel=MODEL.BIN\nport=8080\n'
                               f'threads={args.cpus}\nslots={args.slots}\nctx={args.ctx}\nmetadata=off\n'
                               f'engine=--ple PLE.GGUF\ntoken={token}\n')
    fs = ['-i', 'boot.img']
    sp.run(['mformat', *fs, '-C', '-T', '131072', '-F', '::'], cwd=d, check=True)
    sp.run(['mmd', *fs, '::/EFI', '::/EFI/BOOT'], cwd=d, check=True)
    sp.run(['mcopy', *fs, ROOT / 'build/BOOTAA64.EFI', '::/EFI/BOOT/'], cwd=d, check=True)
    sp.run(['mcopy', *fs, 'LLM.CFG', 'MODEL.BIN', '::/'], cwd=d, check=True)


@contextmanager
def metal_bridge(d, args):
    sp.run(['make', '-s', 'build/metal-head'], cwd=ROOT, check=True)
    with (d / 'mailbox').open('xb') as f:
        f.truncate(128 << 20)
    shaders = []
    if args.metal_head:
        shaders.append(ROOT / 'metal/exact.metal')
    if args.metal_moe:
        shaders.append(ROOT / 'metal/moe.metal')
    with sp.Popen([ROOT / 'build/metal-head', 'weights.raw', 'mailbox', *shaders],
                  cwd=d, stdout=sp.PIPE, text=True, stdin=sp.DEVNULL) as bridge:
        try:
            with selectors.DefaultSelector() as events:
                events.register(bridge.stdout, selectors.EVENT_READ)
                if not events.select(30):
                    raise TimeoutError('Metal initialization timed out')
            status = bridge.stdout.readline().strip()
            if not status.startswith('READY '):
                raise RuntimeError('Metal helper failed to initialize')
            print(status, flush=True)
            yield bridge
        finally:
            bridge.terminate()


def command(args, firmware):
    ssd = args.ple == 'ssd'
    size = 34 if ssd else RAM
    memory = ['-m', f'{size}G']
    if args.metal_head or args.metal_moe:
        high = 'memory-backend-ram' if ssd else 'memory-backend-file,mem-path=ram,offset=896M,share=off'
        memory += ['-machine', 'virt,gic-version=3',
                   '-object', 'memory-backend-ram,id=low,size=768M',
                   '-object', 'memory-backend-file,id=metal,mem-path=mailbox,share=on,size=128M',
                   '-object', f'{high},id=high,size={size * 1024 - 896}M',
                   '-numa', f'node,nodeid=0,memdev=low,cpus=0-{args.cpus - 1}',
                   '-numa', 'node,nodeid=1,memdev=metal',
                   '-numa', 'node,nodeid=2,memdev=high']
    elif ssd:
        memory += ['-machine', 'virt,gic-version=3']
    else:
        memory += ['-object', f'memory-backend-file,id=mem,mem-path=ram,size={RAM}G,share=off',
                   '-machine', 'virt,gic-version=3,memory-backend=mem']
    if ssd:
        memory += ['-drive', 'if=none,id=ple,format=raw,file=ple.raw,readonly=on',
                   '-device', 'virtio-blk-pci,drive=ple,disable-legacy=on']
    return ['qemu-system-aarch64', '-accel', 'hvf', '-cpu', 'host', '-smp', str(args.cpus),
            *memory, '-bios', firmware,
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


def generate(port, token, messages, limit, barrier=None, metal=False, cache_prompt=False):
    payload = {'model': MODEL, 'messages': messages, 'temperature': 0, 'max_tokens': limit,
               'stream': True, 'stream_options': {'include_usage': True}}
    if metal:
        payload.update(cache_prompt=cache_prompt, id_slot=0,
                       chat_template_kwargs={'enable_thinking': False, 'reasoning_effort': 'off'})
    client = http.client.HTTPConnection('127.0.0.1', port, timeout=300)
    if barrier:
        barrier.wait(timeout=10)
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
            if metal and chunk.get('timings'):
                print(json.dumps({'server_timings': chunk['timings']}), flush=True)
            for choice in chunk['choices']:
                text = choice['delta'].get('content')
                if text:
                    stamps.append(time.monotonic())
                    content.append(text)
        else:
            raise RuntimeError('Truncated SSE stream')
    finally:
        client.close()
    if not usage or len(stamps) < 2:
        raise RuntimeError(f'Missing text or token counts: {usage}')
    return usage, ''.join(content), start, stamps


def stream(port, token, first=1, barrier=None):
    messages = [{'role': 'system', 'content': 'Use plain text. Do not explain.'},
                {'role': 'user', 'content': f'List all integers from {first} through {first+99} in ascending order, separated by commas.'}]
    usage, text, start, stamps = generate(port, token, messages, 64, barrier)
    if not usage or usage['completion_tokens'] != 64 or len(stamps) != 64:
        raise RuntimeError(f'Incomplete generation: {usage}')
    expected = ','.join(map(str, range(first, first + 100)))
    if not expected.startswith(''.join(text.split())):
        raise RuntimeError(f'Unexpected sequence: {text!r}')
    result = {'first': first, 'usage': usage, 'content_events': len(stamps), 'ttft_s': round(stamps[0] - start, 3),
              'sha256': hashlib.sha256(text.encode()).hexdigest(),
              'decode_tok_s': round((usage['completion_tokens'] - 1) / (stamps[-1] - stamps[0]), 2)}
    return result, start, stamps[0], stamps[-1]


def smoke(port, token, args):
    cpus = args.cpus
    if request(port, '/readyz').strip() != b'ready':
        raise RuntimeError('Guest memory protection not confirmed')
    request(port, '/v1/models', status=401)
    models = json.loads(request(port, '/v1/models', token))
    if models['data'][0]['id'] != MODEL:
        raise RuntimeError('Unexpected model')
    boot = request_stats(port, token)
    print(json.dumps(boot), flush=True)
    if boot['cpus'] != cpus or boot['threads'] != cpus or boot['model_file_bytes'] != FILES[0][1]:
        raise RuntimeError('Unexpected worker count or GGUF size')
    if (boot['slots'], boot['mtp_depth'], boot['ple_disk_bytes']) != (
            args.slots, args.mtp, FILES[1][1] if args.ple == 'ssd' else 0):
        raise RuntimeError('Unexpected slot count, MTP depth or PLE backing')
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
    serial = {}
    starts = range(1, 2 * args.slots, 2)
    for first in (1, 1, *starts):
        result = stream(port, token, first)[0]
        print(json.dumps(result), flush=True)
        if serial.setdefault(first, result['sha256']) != result['sha256']:
            raise RuntimeError('Serial response changed')
    if args.slots > 1:
        barrier = Barrier(args.slots)
        with ThreadPoolExecutor(max_workers=args.slots) as pool:
            runs = list(pool.map(lambda first: stream(port, token, first, barrier), starts))
        if max(r[2] for r in runs) >= min(r[3] for r in runs):
            raise RuntimeError('No overlap of all active streams')
        if any(r[0]['sha256'] != serial[r[0]['first']] for r in runs):
            raise RuntimeError('Concurrent response differs from sequential output')
        end = max(r[3] for r in runs)
        print(json.dumps({'concurrent': [r[0] for r in runs],
                          'aggregate_decode_tok_s': round(args.slots * 63 / (end - min(r[2] for r in runs)), 2),
                          'aggregate_e2e_tok_s': round(args.slots * 64 / (end - min(r[1] for r in runs)), 2)}), flush=True)
    stats = request_stats(port, token)
    print(json.dumps(stats), flush=True)
    if args.slots > 1 and stats['peak_active_slots'] != args.slots:
        raise RuntimeError('Not all slots active')
    if args.mtp and not 0 < stats['mtp_accepted'] <= stats['mtp_drafts'] <= stats['mtp_batches'] * args.mtp:
        raise RuntimeError('MTP did not verify drafts')
    if args.ple == 'ssd' and not (stats['ple_hits'] and stats['ple_misses']):
        raise RuntimeError('SSD cache not exercised')
    if args.terminal:
        from terminal_bench import benchmark
        benchmark(port, token, generate)
        final = request_stats(port, token)
        print(json.dumps(final), flush=True)
        if args.reuse_prefix and not final['reused_tokens']:
            raise RuntimeError('Expected a reusable system prompt')
    if args.long_terminal:
        from terminal_bench import benchmark
        before = request_stats(port, token)
        benchmark(port, token, generate, long_prompt=True)
        after = request_stats(port, token)
        print(json.dumps({'long_counters': {k: after[k] - before[k] for k in (
            'reused_tokens', 'mtp_drafts', 'mtp_accepted', 'mtp_batches', 'ple_hits', 'ple_misses')}}), flush=True)
        if args.reuse_prefix and after['reused_tokens'] == before['reused_tokens']:
            raise RuntimeError('No long prefix hits')
        if args.mtp and after['mtp_drafts'] == before['mtp_drafts']:
            raise RuntimeError('No drafts in long context')
    if args.reuse_prefix:
        check_prefix(port, token)


def check_prefix(port, token):
    previous = request_stats(port, token)['reused_tokens']
    for answer, repeat in [('blue', False), ('blue', True), ('green', False), ('green', True)]:
        system = f'Your answer must be {answer}. Use only that single word. ' + ' '.join(
            f'Ignore example number {i}.' for i in range(20))
        messages = [{'role': 'system', 'content': system}, {'role': 'user', 'content': 'What is the required word?'}]
        data = {'model': MODEL, 'messages': messages, 'temperature': 0, 'max_tokens': 8}
        result = json.loads(request(port, '/v1/chat/completions', token, data))
        text = result['choices'][0]['message']['content'].strip().rstrip('.').lower()
        reused = request_stats(port, token)['reused_tokens']
        if text != answer or (reused > previous) != repeat:
            raise RuntimeError(f'Prefix isolation: {text!r}, expected {answer}, reused {reused - previous}')
        print(json.dumps({'answer_word': text, 'reused': reused - previous}), flush=True)
        previous = reused


def request_stats(port, token):
    return json.loads(request(port, '/v1/internal/boot', token))


def swap_used():
    usage = ctypes.create_string_buffer(32)
    size = ctypes.c_size_t(len(usage))
    if ctypes.CDLL(None).sysctlbyname(b'vm.swapusage', usage, ctypes.byref(size), None, 0):
        raise OSError('Cannot read macOS swap usage')
    return struct.unpack_from('Q', usage, 16)[0]


def serve(vm, args, token, key, smoke_test, bridge):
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
            if bridge and bridge.poll() is not None:
                vm.terminate()
                raise RuntimeError('Metal helper stopped')
            if checks and checks.done():
                checks.result()
                stats = request_stats(args.port, token)
                print(json.dumps({'final': stats}), flush=True)
                if stats['metal_errors']:
                    raise RuntimeError('Guest reported a Metal error')
                if any(stats[k] != int(getattr(args, k)) for k in ('share_prefix', 'metal_head', 'metal_moe')):
                    raise RuntimeError('Guest flags differ from the launch options')
                if args.metal_head and not (stats['metal_checks'] and stats['metal_calls']):
                    raise RuntimeError('No verified Metal output projection')
                if args.metal_moe and not (stats['moe_checks'] and stats['moe_calls'] and stats['moe_pairs']):
                    raise RuntimeError('No verified Metal expert batch')
                print(f'Smoke passed. Sampled peak RSS {peak/GIB:.2f} GiB', flush=True)
                return
            now = time.monotonic()
            if now >= sample:
                pids = f'{vm.pid},{bridge.pid}' if bridge else str(vm.pid)
                rss = sp.run(['ps', '-o', 'rss=', '-p', pids], capture_output=True).stdout.split()
                peak = max(peak, sum(map(int, rss)) * 1024)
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
            if not checks:
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
            tail = (tail + data)[-2048:]
            if b'[exit ' in tail or b'*** fatal:' in tail:
                raise RuntimeError(f'Guest halted: {tail[-256:]!r}')
            if not ready and b'http: listening on ' in tail and b'\n' in tail.split(b'http: listening on ')[1]:
                ready = True
                print(f'\nHVF ready in {time.monotonic()-started:.2f} s, sampled peak RSS {peak/GIB:.2f} GiB', flush=True)
                if args.action == 'smoke':
                    if b'prompt chunks: no memory' in tail:
                        raise RuntimeError('Insufficient memory for batched prompt processing')
                    checks = runner.submit(smoke_test, args.port, token, args)
                    continue
                print(f'http://127.0.0.1:{args.port}/v1  Bearer token file: {key}', flush=True)


def interrupt(signum, frame):
    raise KeyboardInterrupt


def main(smoke_test=smoke):
    signal.signal(signal.SIGTERM, interrupt)
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=['run', 'smoke'])
    parser.add_argument('--weights', type=Path, default=ROOT / 'weights')
    parser.add_argument('--port', type=int, default=18084)
    parser.add_argument('--cpus', type=int, choices=range(1, 15), default=6)
    parser.add_argument('--metal-head', action='store_true', help='Offload individual Qwen4 output projections to the Mac GPU')
    parser.add_argument('--metal-moe', action='store_true', help='Offload batched Q4_K expert gate and up projections during prefill')
    parser.add_argument('--slots', type=int, choices=range(1, 4), default=3)
    parser.add_argument('--mtp', type=int, choices=range(3), default=0)
    parser.add_argument('--ple', choices=['mapped', 'ssd'], default='mapped')
    parser.add_argument('--reuse-prefix', action='store_true', help='Retain the first prompt segment within each slot')
    parser.add_argument('--share-prefix', action='store_true', help='Reuse matching system prefixes across slots in one trusted VM')
    parser.add_argument('--terminal', action='store_true', help='Run generated commands in isolated Docker containers during smoke')
    parser.add_argument('--long-terminal', action='store_true', help='Include Bash reference text in the Docker benchmark')
    parser.add_argument('--ctx', type=int, choices=[1024, 2048, 4096, 8192], default=2048)
    args = parser.parse_args()
    if args.share_prefix:
        if args.slots < 2:
            parser.error('--share-prefix requires at least two slots')
        args.reuse_prefix = True
    if args.long_terminal and (args.ctx != 8192 or args.action != 'smoke'):
        parser.error('--long-terminal requires smoke --ctx 8192')
    if args.terminal and args.action != 'smoke':
        parser.error('--terminal requires smoke')
    if not 1024 <= args.port <= 65535:
        parser.error('Choose an unprivileged TCP port')
    if platform.system() != 'Darwin' or platform.machine() != 'arm64':
        parser.error('Requires native Apple silicon macOS')
    if args.cpus > int(sp.check_output(['sysctl', '-n', 'hw.logicalcpu'])):
        parser.error('--cpus exceeds the host CPU count')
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
        with (metal_bridge(d, args) if args.metal_head or args.metal_moe else nullcontext()) as bridge, \
                sp.Popen(command(args, firmware), cwd=d, stdin=sp.DEVNULL, stdout=sp.PIPE, stderr=sp.STDOUT) as vm:
            try:
                serve(vm, args, token, key, smoke_test, bridge)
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
