<div align="center">

# llm.asm / M4 Pro

**Run a Qwen4 server in an ARM64 QEMU VM on Apple silicon.**

`Apple M4 Pro` · `AArch64 assembly` · `UEFI` · `QEMU + HVF` · `MIT`

[Quick start](#quick-start) | [Results](#results) | [Inside the guest](#inside-the-guest) | [Origins](#origins)

</div>

```text
macOS  ──  127.0.0.1:18084  ──  QEMU / Hypervisor.framework
                                  │
                                  └── ARM64 virtual machine
                                      BOOTAA64.EFI
                                        ├── NVMe   → Qwen4 weights
                                        ├── virtio-blk or memory → n-gram embeddings
                                        └── EL1    → inference + TCP/IP + HTTP
```

The guest leaves UEFI boot services and runs its own kernel. It serves chat completions without a guest OS distribution, Python runtime or llama.cpp. QEMU provides the virtual devices.

## Quick start

The [launcher](m4.py) requires native Apple silicon macOS and at least 64 GiB of unified memory. Start in the repository root with native arm64 Python, Make, Clang and Homebrew available. The test log covers arm64 Python 3.12.10. Leave room for both downloads and the temporary files. Stop other large models before starting the VM.

```sh
brew install aarch64-elf-binutils qemu mtools
make -j6
python3 test_iq4xs.py
```

The IQ4_XS test should print `OK`. QEMU must support `-accel hvf`. The launcher has no emulation fallback. It looks for `share/qemu/edk2-aarch64-code.fd` under Homebrew's QEMU prefix, creates temporary files in `build/` and forwards `127.0.0.1:18084` by default. Keep that port free.

Download both [Unsloth UD-Q4_K_M shards](https://huggingface.co/unsloth/Qwen4-35B-A3B-GGUF/tree/3260a77d6f04ad2a5b227b1915b6a1d148140fad/UD-Q4_K_M) into `weights/`. If you have the files already, use `make smoke ARGS='--weights /path/to/shards'`. Pass the directory containing both files. Their names, sizes and SHA-256 digests must match the values in [m4.py](m4.py).

```sh
mkdir -p weights
base=https://huggingface.co/unsloth/Qwen4-35B-A3B-GGUF/resolve/3260a77d6f04ad2a5b227b1915b6a1d148140fad/UD-Q4_K_M
(
  set -e
  for n in 1 2; do
    file=Qwen4-35B-A3B-UD-Q4_K_M-0000${n}-of-00002.gguf
    curl -fL -C - "$base/$file" -o "weights/$file"
  done
  make smoke
)
```

If a partial file remains, set `base` as above and `file` to the incomplete filename. Rerun the `curl` line to try resuming. If `curl` reports that it cannot resume, move the partial file aside and repeat the command without `-C -`. If the loop stopped before the second download, set `file` to the second filename and run the `curl` line for that shard too. Run `make smoke` once both files are present.

`make smoke` verifies the files and prepares the VM before starting QEMU. The 480-second startup timeout begins after QEMU starts. The test expects `ready` from `/readyz`, then HTTP 401 from `/v1/models` without a token and HTTP 200 with the generated token. It checks the model ID, guest settings and two short answers.

The launcher defaults to three slots and accepts `--slots 1`, `--slots 2` or `--slots 3`. After two counting warmups, `make smoke` sends one distinct counting prompt per slot in sequence. With two or three slots it repeats the prompts concurrently. The latest first text event must precede the earliest last text event. For each prompt, the SHA-256 hashes of the sequential and concurrent response texts must match. The guest must report `peak_active_slots` equal to the slot count. On success, `make smoke` prints `Smoke passed. Sampled peak RSS` followed by the measurement and stops the VM.

For an interactive session run `make run` or `make run ARGS='--weights /path/to/shards'` for an external directory. Leave it in the foreground. In a second terminal set `KEY` to the token file path printed by the launcher:

```sh
curl -fsS http://127.0.0.1:18084/v1/chat/completions \
  -H "Authorization: Bearer $(cat "$KEY")" \
  -H 'Content-Type: application/json' \
  -d '{"model":"Qwen4-35B-A3B","messages":[{"role":"user","content":"What is 17 + 25?"}],"temperature":0,"max_tokens":16}'
```

A successful request returns JSON with the answer in `choices[0].message.content`. Press Ctrl-C in the first terminal to stop QEMU. On normal shutdown the launcher removes the temporary directory and the files it created there. Your two GGUF files stay in place. No startup service is installed.

## Run concurrent requests

Complete the [quick start](#quick-start) first. Keep both verified GGUF shards in `weights/` for the commands below.

```sh
make smoke ARGS='--cpus 10 --slots 3 --ctx 2048 --ple ssd --mtp 2'
make run ARGS='--cpus 10 --slots 3 --ctx 2048 --ple ssd --mtp 2'
```

In this example, look for `"peak_active_slots": 3` in the `make smoke` output. Use `--slots 1` to skip the concurrency and peak slot checks.

`make run` starts the server at `http://127.0.0.1:18084` by default. Use the bearer token from the file printed by the current run. Each launch creates a new token.

`--ple ssd` attaches the second shard as a read-only virtio block device. The guest reads rows on demand through a 64 MiB page cache. `--ple mapped` stages the table in a memory file. The default is `mapped`.

`--mtp 1` and `--mtp 2` use Qwen4's prediction block to propose up to one or two tokens per step. The decoder compares proposals with the main model's tokens until the first mismatch. It discards the mismatched token and any remaining proposals, then restores the state at the accepted prefix. To reproduce the test use temperature zero and omit log probabilities and grammars. `--mtp 0` disables speculation and is the default.

With `--reuse-prefix`, each Qwen4 slot can retain tokens and state for one eligible system prefix in the VM. Use it only with trusted clients. The [matcher](aarch64/prefix.inc) requires at least 64 prefix tokens after alignment. If the checkpoint allocation fails, the slot skips the save.

After the [quick start](#quick-start), run `make smoke ARGS='--reuse-prefix --slots 1'` without other traffic. If your shards are outside `weights/`, add `--weights /path/to/shards` inside `ARGS`. The [check_prefix test](m4.py) prints `reused`, the increase in the VM-wide `reused_tokens` counter per request. Expect `blue` twice, then `green` twice. For each color, expect zero first and a positive value on the repeat.

Read `/v1/internal/boot` with the current bearer token to see the guest settings and counters. For `Unexpected slot count, MTP depth or PLE backing`, compare `slots` and `mtp_depth` with your flags. Check that `ple_disk_bytes` equals the second shard's size for `ssd` and zero for `mapped`. For `Not all slots active`, compare `peak_active_slots` with `--slots`. If the memory guard stops the VM, reduce `--ctx` or `--slots`. If using `mapped`, try `--ple ssd`.

### Share a system prompt across slots

Use `--share-prefix` only for clients that trust each other. Response timing could reveal a cache hit. The flag enables `--reuse-prefix` and requires at least two slots. If requests share an eligible system prefix, one slot can process it and the others can copy the state. `shared_tokens` counts tokens copied across slots and is included in `reused_tokens`.

### Try the Mac GPU

The Metal helper requires macOS 15 or later.

`--metal-head` sends individual output projections, including MTP drafts, to a [Metal helper](metal/bridge.m) on macOS. The helper uses the pinned model's Q8_0 output matrix. The VM exchanges 2,048 activations and 248,320 logits through shared memory. On completed Metal calls 1, 257, 513 and so on, the guest compares four logits at a time against the CPU result, stopping at the first bitwise mismatch or the end of the vector.

A difference, unsupported shape, missing ready signal during inference or projection timeout switches the guest to CPU projection. A helper startup timeout aborts launch. If the helper exits during inference, the launcher stops the VM. Inspect `metal_calls`, `metal_checks`, `metal_errors` and `kv_bits` in the final smoke output. Omit `--metal-head` to run the projection on the CPU.

`--metal-moe` lets the [guest](aarch64/metal_moe.inc) send routed experts' gate and up projections to the [GPU](metal/moe.metal) during prompt processing. The CPU handles routing, the shared expert when present, SiLU, down projections and expert accumulation. Both `--metal-head` and `--metal-moe` are optional.

The guest checks eligibility for each layer. It requires batch mode with `g_q4_on` and `q4kb_on` set, 16 to 128 tokens, layer index 8 through 31, Q4_K gate and up weights, 256 experts, eight routes per token, input width 2,048 and expert width 512. The down projection must have engine type 0 and an available CPU kernel. If the mailbox is unavailable at submission, the guest disables both GPU paths.

For the first 24 completed expert jobs and every 257th completion, the guest uses CPU results and checks the GPU output bit for bit before SiLU. A mismatch disables expert offload. A mailbox timeout disables both GPU paths. Check `metal_errors` for failures. `moe_calls` counts completed expert jobs, `moe_checks` counts full matches and `moe_pairs` counts token-expert pairs, including verification jobs.

Use `--ple ssd` for the expert comparison below. The memory guard stopped [two trials](moe-results.json): expert offload with mapped embeddings and combined head and expert offload with SSD embeddings. The [Metal helper](metal/bridge.m) maps 6.75 GiB of expert weights. Sampled process RSS does not measure total unified memory use.

### Compare three-slot configurations

`test_shared.py` requires exactly three slots, `--ctx 8192` and either `--share-prefix` or `--reuse-prefix`. The commands below use the default `--slots 3` and the pinned Qwen4-35B-A3B model.

Use an isolated Apple silicon Mac with at least 64 GiB of memory and 10 logical CPUs for generated commands. Use `--share-prefix` only with mutually trusted clients in one VM. The helper for `--metal-head` and `--metal-moe` requires macOS 15 or newer. Complete the [quick start](#quick-start) with native arm64 Python, Clang, Make, Homebrew QEMU with EDK2 and mtools. Keep `build/BOOTAA64.EFI` and both pinned shards in their quick start locations. Start Docker and [pull the test image](#test-terminal-commands). Run from the repository root with the original [prefill-results.json](prefill-results.json). Its last run must contain the `jobs`, `csv` and `versions` answers and the long prefix counter.

```sh
make
python3 test_shared.py smoke --cpus 10 --ctx 8192 --mtp 2 --reuse-prefix
python3 test_shared.py smoke --cpus 10 --ctx 8192 --mtp 2 --share-prefix
python3 test_shared.py smoke --cpus 10 --ctx 8192 --mtp 2 --share-prefix --metal-head
```

Compare expert offload with the CPU in a trusted VM using the same setup and SSD embeddings:

```sh
python3 test_shared.py smoke --cpus 10 --ctx 8192 --mtp 2 --share-prefix --ple ssd
python3 test_shared.py smoke --cpus 10 --ctx 8192 --mtp 2 --share-prefix --ple ssd --metal-moe
```

Each `test_shared.py` command starts a fresh VM after the launch checks pass. The test runs three concurrent terminal tasks with cold slots, with warm slots and after replacing one cached prompt. It compares responses with the archived outputs, checks prefix isolation and executes the generated commands in Docker. Look for `Smoke passed` at the end of each run.

## Test terminal commands

Both benchmark flags require `smoke`. The optional [benchmark](terminal_bench.py) executes generated Bash commands in disposable Docker containers. Use an isolated test machine with Docker running. The harness sets `--network none` and requests no host directory mounts. Commands run as an unprivileged user with a read-only root filesystem, a temporary work directory and resource limits.

```sh
docker pull python@sha256:229a2c5bfa27522db7815ea81f9bed70af17ccb9de9fc7ad142b1877b5830d36
make smoke ARGS='--cpus 10 --slots 3 --ctx 8192 --ple ssd --mtp 2 --reuse-prefix --terminal --long-terminal'
```

`--terminal` asks for one JSON command per task. `--long-terminal` adds the Bash built-in reference to the system message and requires `--ctx 8192`. Inspect the `result` status for each task: log aggregation, final job states, quoted CSV and numeric versions. Wrong answers and invalid JSON can still produce `Smoke passed`. Docker exceptions and failed server checks, including enabled prefix and MTP checks, can stop the run. This is a one-turn test with fixed inputs. It does not exercise native function calling or an autonomous agent loop.

## Results

### Three slots with batched expert offload

On the M4 Pro, keep expert projections on the CPU for this workload. The [comparison](moe-results.json) used `--ple ssd`, `--share-prefix`, MTP2 and ten vCPUs. We ran two fresh VMs per configuration in GPU, CPU, CPU, GPU order. All three requests share 3,728 prefix tokens. The guest used 8,192 tokens per slot and a 32-bit KV cache.

| Mode | Cold group, s | First text, s | Warm group, s | Warm tok/s |
| :--- | ---: | ---: | ---: | ---: |
| CPU | 46.89 | 40.06 | 9.45 | 40.21 |
| Metal MoE | 61.88 | 54.90 | 10.74 | 35.49 |

Each value is the median of two runs. The client measures group time from just before the earliest POST to just after the last `generate` call returns. This excludes VM startup and Docker. First text is the median time to the first nonempty text event within each cold group, then the median across runs. Warm throughput divides 380 total output tokens by each warm group's elapsed time. The comparison covers three fixed terminal tasks: `jobs`, `csv` and `versions`.

### Earlier prefill measurements with four slots

[Prefill measurements](prefill-results.json) cover three scheduler configurations. The last run used 10 vCPUs, four 8,192-token slots, MTP2 and `--ple mapped`. In one VM session, the 3,826-token log task took 29.54, 25.84 and 25.88 seconds to return the first text. The [earlier build](https://github.com/ch3rrydrunk/llm.asm-m4/tree/a6abc2599382c8c6dd6548f7e488f7237fdb9eaa) limited prefill batches to 16 tokens and recorded 34.63 seconds once. All four responses failed validation with `invalid_json`.

Timings exclude VM startup. We kept the filesystem cache. Both repeats showed zero increase in `reused_tokens`. Across the four long tasks, median generation speed went from 58.91 to 56.73 tok/s.

Combined decode throughput for four simultaneous counting streams was 61.34 tok/s (median of four trials), below the earlier single observation of 79.83 tok/s. The interval starts at the earliest first text event and ends at the latest last event. The calculation excludes the first token of each stream.

### Earlier terminal tasks with four slots configured

The table uses the `runs` section of the [measurements and generated commands](swarm-results.json). The guest used ten vCPUs, four 8,192-token slots and prefix reuse. The comparison server used llama.cpp b13368 with Metal, four 65,536-token slots, Q8 KV and MTP2. Both used Qwen4-35B-A3B UD-Q4_K_M, the same prompts, temperature zero and a 192-token output cap.

| Engine | Short tok/s | Long tok/s | First long TTFT | Repeat TTFT | Repeat response | QEMU sampled peak RSS |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| CPU, SSD, MTP off | 39.75 | 40.41 | 43.64 s | 1.45 s | 4.56 s | 29.47 GiB |
| CPU, SSD, MTP1 | 44.88 | 49.42 | 44.08 s | 1.91 s | 4.59 s | 28.68 GiB |
| CPU, SSD, MTP2 | 52.00 | 52.25 | 42.81 s | 1.48 s | 3.65 s | 29.60 GiB |
| CPU, mapped, MTP2 | 57.92 | 58.91 | 34.63 s | 1.24 s | 3.16 s | 32.07 GiB |
| Metal, MTP2 | 66.89 | 65.75 | 9.36 s | 0.34 s | 1.89 s | n/a |

Rates are medians of four requests per prompt size, including unsuccessful answers. Each rate divides the number of nonempty text events after the first by the time between the first and last events on the client. Short prompts had 423 to 447 tokens. Long prompts had 3,823 to 3,847. TTFT runs from the start of the client request to the first nonempty text event. Repeat columns use the median of the last three long requests with different questions. Response time is TTFT plus the interval from first to last text event, before Docker starts. Metal reused 294 tokens on the first long request and 3,745 on each subsequent request.

RSS is the highest sample taken while QEMU was running, including VM startup. The launcher reads both shards for verification before starting QEMU. These runs do not measure cold disk performance.

Each configuration in the table passed all four short tasks and three long tasks. On the long log task, the evaluator rejected the response as invalid JSON. There is one record per configuration in this series.

In a separate counting test, the mapped MTP2 guest produced 79.83 tok/s across four simultaneous streams. Each stream produced 64 tokens and matched its sequential reference. Excluding the first token of each stream gives 252 tokens over the interval from the earliest first text event to the latest last event. This figure measures combined throughput on predictable text.

### Original single-slot baseline

[Three boots, nine streams](results.json) on a Mac mini M4 Pro with 64 GiB, macOS 26.1, QEMU 11.1.4, HVF and six vCPUs.

Each time, Qwen4 answered `17 + 25` with `42` and named `Tokyo` as the capital of Japan. Each counting stream had 55 input tokens and 64 output tokens.

| Boot | Host to listening | EFI to listening | First stream | Second | Third |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 44.58 s | 39.300 s | 35.92 tok/s | 47.59 tok/s | 47.10 tok/s |
| 2 | 44.62 s | 39.345 s | 37.07 tok/s | 47.74 tok/s | 47.20 tok/s |
| 3 | 45.06 s | 39.750 s | 36.42 tok/s | 47.80 tok/s | 47.19 tok/s |

The current [host launcher](m4.py) starts its timer just after spawning QEMU and stops it after reading the complete listening message from QEMU's output. That excludes file checks and staging.

The current client checks the counting prefix, 64 completion tokens and 64 text events. It does not check whether the model reaches 100. After parsing each JSON event on loopback, the client timestamps nonempty `delta.content` values. It divides `completion_tokens - 1` by the elapsed seconds between the first and last timestamps.

Median client-side decode was **47.19 tok/s** across all nine requests. The first stream on each boot was slower than the repeats. This short counting test does not measure terminal task success, long prompts or concurrent agents.

## Inside the guest

| Component | What happens |
| :--- | :--- |
| Boot | A 64 MiB FAT32 volume holds the EFI image, configuration and a 32-byte descriptor. |
| [Main shard](aarch64/baremetal/platform/m4.s) | The launcher asks `cp -c` to clone the 23,664,328,800-byte file and pads the copy to a sector boundary. UEFI Disk I/O reads the copy through a second NVMe controller. |
| [PLE](aarch64/qwen4.inc) | The guest looks up rows of the 11,520,258,240-byte shard by token history, in memory or through the [block driver](aarch64/baremetal/platform/ple_disk.s). |
| [IQ4_XS](aarch64/iq4xs.inc) | A NEON decoder expands blocks of 256 weights for TIE's Q8 conversion path. The [test](test_iq4xs.py) compares generated blocks against a Python reference. |
| HTTP | Three slots, six vCPUs and 2,048 context tokens by default. The launcher generates a fresh bearer token and forwards a loopback port. Keep the server local. |

QEMU provides 34 GiB of guest RAM for `ssd` and 44 GiB for `mapped`. In mapped mode the launcher writes the 10.73 GiB PLE file into the memory image at offset 1 GiB. Guest memory capacity and sampled host RSS measure different things. Neither measures all memory used by virtualization and the filesystem cache.

The [launcher](m4.py) samples system swap just after starting QEMU. It stops the VM if a sample shows at least 1 GiB of swap growth from that baseline or at least 39 GiB of combined RSS for QEMU and the optional Metal helper. A `kern.memorystatus_vm_pressure_level` sample of 4 or higher also stops the VM. Consecutive samples other than 1 trigger a stop once they span more than five seconds. Sampling can miss brief peaks.

The guest reported `model check: unverified` and `no MODEL.CRC`. SHA-256 verification takes place on the host before staging.

When `g_tok_tpl == 18`, the [chat formatter](aarch64/baremetal/engine/asmllm.s) inserts `Reasoning effort is set to off.`

### Prompt batch limits

Read `prefill_max` in `/v1/internal/boot`. The [default value](aarch64/constants.inc) of `TFB_PF_MAX` is 128. With multiple slots configured, the [worker](aarch64/main.s) caps the first batch at 16 tokens when no prefix was restored. Without `--share-prefix`, two or more slots in a nonzero state trigger the same cap. With `--share-prefix`, the worker processes at most one prompt chunk per round and caps subsequent chunks at 16 tokens if at least one slot is in state 2 or higher.

## Origins

[Alexey Fateev's llm.asm](https://github.com/alesha-pro/llm.asm) started the project. This edition vendors the ARM64 engine, kernel and networking code from [Jordan Ritter's TIE fork at 179de96](https://github.com/jpr5/llm.asm/tree/179de9607b03fcfbedb39784993a4bad35b02489). TIE already provides [Qwen4 inference](https://github.com/jpr5/llm.asm/blob/179de9607b03fcfbedb39784993a4bad35b02489/docs/QWEN4.md). The M4 work connects the split model to the firmware loader, adds IQ4_XS decoding and provides the Mac launcher.

[MIT](LICENSE) covers the code. Download the weights separately.
