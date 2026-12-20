from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import sys
from threading import Barrier
import time

import m4
from terminal_bench import CASES, INSTRUCTIONS, SYSTEM, evaluate, shell_reference


COUNTERS = ('reused_tokens', 'shared_tokens', 'mtp_drafts', 'mtp_accepted', 'mtp_batches',
            'metal_calls', 'metal_checks', 'metal_errors', 'moe_calls', 'moe_checks', 'moe_pairs')


def messages(system, user):
    return [{'role': 'system', 'content': system}, {'role': 'user', 'content': user}]


def benchmark_shared(port, token, args):
    if args.slots != 3 or args.ctx != 8192 or not args.reuse_prefix:
        raise ValueError('Requires --slots 3 --ctx 8192 and either --share-prefix or --reuse-prefix')
    before = m4.request_stats(port, token)
    print(json.dumps({'boot': before, 'share_prefix': args.share_prefix}), flush=True)
    if (before['slots'], before['mtp_depth'], before['threads']) != (3, args.mtp, args.cpus) or not before['reuse_prefix']:
        raise RuntimeError('Unexpected guest configuration')
    if before['peak_active_slots'] or any(before[k] for k in COUNTERS):
        raise RuntimeError('Cold group requires an unused guest')

    archive = json.loads((m4.ROOT / 'prefill-results.json').read_text())['runs'][-1]['observations']
    refs = {r['long_terminal']: r for r in archive if r.get('long_terminal') in ('jobs', 'csv', 'versions')}
    cases = [case for case in CASES if case[0] in refs]
    if len(cases) != 3:
        raise ValueError('Missing archived terminal cases')
    prefix = next(r['long_counters']['reused_tokens'] for r in archive if 'long_counters' in r) // 3
    system = SYSTEM + shell_reference()
    barrier = Barrier(3)

    def check_group(phase, reused, shared, **metrics):
        nonlocal before
        after = m4.request_stats(port, token)
        delta = {k: after[k] - before[k] for k in COUNTERS}
        before = after
        print(json.dumps({'phase': phase, 'peak_active_slots': after['peak_active_slots'], **metrics, **delta}), flush=True)
        if delta['metal_errors'] or bool(delta['metal_calls']) != args.metal_head:
            raise RuntimeError(f'{phase}: unexpected Metal activity')
        if bool(delta['moe_calls']) != args.metal_moe or not 16 * 8 * delta['moe_calls'] <= delta['moe_pairs'] <= 128 * 8 * delta['moe_calls']:
            raise RuntimeError(f'{phase}: unexpected expert dispatch counts')
        if args.metal_moe and phase == 'cold' and not 24 <= delta['moe_checks'] < delta['moe_calls']:
            raise RuntimeError('Expected both verified and offloaded expert batches')
        if after['peak_active_slots'] != 3:
            raise RuntimeError('Expected three active slots')
        if (delta['reused_tokens'], delta['shared_tokens']) != (reused, shared):
            raise RuntimeError(f'{phase}: expected {reused} reused tokens including {shared} shared tokens')
        if args.mtp and phase in ('cold', 'warm'):
            if not 0 < delta['mtp_accepted'] <= delta['mtp_drafts'] <= delta['mtp_batches'] * args.mtp:
                raise RuntimeError(f'{phase}: MTP draft verification failed')

    def terminal(case):
        name, _, prompt, _, _ = case
        usage, text, start, stamps = m4.generate(port, token, messages(system, prompt + INSTRUCTIONS), 192, barrier)
        end = time.monotonic()
        elapsed = stamps[-1] - stamps[0]
        row = {'case': name, 'usage': usage, 'text': text, 'sha256': hashlib.sha256(text.encode()).hexdigest(),
               'content_events': len(stamps), 'ttft_s': round(stamps[0] - start, 4), 'seconds': round(end - start, 4),
               'decode_s': round(elapsed, 4), 'decode_tok_s': round((len(stamps) - 1) / elapsed, 2)}
        return row, start, stamps[0], stamps[-1], end

    def word(answer, concurrent=True):
        instruction = f'Your answer must be {answer}. Use only that single word. ' + ' '.join(
            f'Ignore example number {i}.' for i in range(20))
        data = {'model': m4.MODEL, 'messages': messages(instruction, 'What is the required word?'),
                'temperature': 0, 'max_tokens': 8}
        if concurrent:
            barrier.wait(timeout=10)
        start = time.monotonic()
        result = json.loads(m4.request(port, '/v1/chat/completions', token, data))
        return {'case': answer, 'text': result['choices'][0]['message']['content'], 'usage': result['usage'],
                'seconds': round(time.monotonic() - start, 4)}

    imported = 2 * prefix if args.share_prefix else 0
    generated = {}
    with ThreadPoolExecutor(max_workers=3) as pool:
        refill = prefix if args.share_prefix else 0
        for phase, reused, shared in [('cold', imported, imported), ('warm', 3 * prefix, 0),
                                      ('reassign', 2 * prefix + refill, refill)]:
            if phase == 'reassign':
                changed = word('blue', concurrent=False)
                check_group('replace', 0, 0, requests=[changed])
                if changed['text'].strip().rstrip('.').lower() != changed['case']:
                    raise RuntimeError(f'Unexpected response during slot replacement: {changed["text"]!r}')
            runs = list(pool.map(terminal, cases))
            rows, starts, firsts, lasts, ends = zip(*runs)
            wall = max(ends) - min(starts)
            overlap = max(firsts) < min(lasts)
            check_group(phase, reused, shared, requests=rows, seconds=round(wall, 4), overlap=overlap,
                        aggregate_e2e_tok_s=round(sum(r['usage']['completion_tokens'] for r in rows) / wall, 2))
            if not overlap and (phase != 'reassign' or args.share_prefix):
                raise RuntimeError(f'{phase}: streams did not overlap')
            for row in rows:
                name = row['case']
                for key in ('text', 'sha256', 'usage', 'content_events'):
                    if row[key] != refs[name][key]:
                        raise RuntimeError(f'{phase}/{name}: {key} differs from archived serial output')
            generated[phase] = rows

        rows = list(pool.map(word, ('blue', 'green', 'black')))
        check_group('mismatch', 0, 0, requests=rows)
        if len({r['usage']['prompt_tokens'] for r in rows}) != 1:
            raise RuntimeError('Expected equal prompt lengths')
        for row in rows:
            if row['text'].strip().rstrip('.').lower() != row['case']:
                raise RuntimeError(f'Incorrect answer for {row["case"]}')

    for phase, rows in generated.items():
        for row, (name, filename, _, content, expected) in zip(rows, cases):
            verdict = evaluate(row['text'], filename, content, expected)
            print(json.dumps({'phase': phase, 'case': name, 'result': verdict}), flush=True)
            if verdict != 'pass':
                raise RuntimeError(f'{phase}/{name}: {verdict}')


if __name__ == '__main__':
    if sys.argv[1:2] != ['smoke']:
        sys.exit('Usage: python3 test_shared.py smoke (--share-prefix | --reuse-prefix) --ctx 8192 --mtp 2 [options]')
    try:
        m4.main(benchmark_shared)
    except KeyboardInterrupt:
        sys.exit(130)
