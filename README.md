<div align="center">

# llm.asm / M4 Pro

**Boot Qwen4 straight into an ARM64 inference server.**

`Apple M4 Pro` · `AArch64 assembly` · `UEFI` · `QEMU + HVF` · `MIT`

[Quick start](#quick-start) | [Results](#results) | [Inside the guest](#inside-the-guest) | [Origins](#origins)

</div>

```text
macOS  ──  127.0.0.1:18084  ──  QEMU / Hypervisor.framework
                                  │
                                  └── ARM64 virtual machine
                                      BOOTAA64.EFI
                                        ├── NVMe   → Qwen4 weights
                                        ├── memory → n-gram embedding table
                                        └── EL1    → inference + TCP/IP + HTTP
```

The guest leaves UEFI boot services and runs its own kernel. It serves chat completions without a guest OS distribution, Python runtime or llama.cpp. macOS stays in charge of the Mac. QEMU provides the virtual devices. All inference runs on CPU. This project does not boot Apple hardware directly or use Metal.

## Quick start

The [launcher](m4.py) requires native Apple silicon macOS and at least 64 GiB of unified memory. We used a Mac mini M4 Pro with Python 3.12.10, Make, Clang and Homebrew. Start in the repository root. Leave room for both downloads and the temporary files. Stop other large models before starting the VM.

```sh
brew install aarch64-elf-binutils qemu mtools
make -j6
python3 test_iq4xs.py
```

QEMU must support `-accel hvf`. The launcher has no emulation fallback. It looks for `share/qemu/edk2-aarch64-code.fd` under Homebrew's QEMU prefix, creates temporary files in `build/` and forwards `127.0.0.1:18084` by default. Keep that port free.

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

If a partial file remains, set `base` as above and `file` to the incomplete filename. Rerun the `curl` line to try resuming. If the server refuses, move the partial file aside and download that shard from scratch. Run `make smoke` once both files are present.

`make smoke` allows 480 seconds for the listening message. If the recent console output at that point contains `prompt chunks: no memory`, the check fails. The client expects `ready` from `/readyz`, HTTP 401 from `/v1/models` without a token and `Qwen4-35B-A3B` as the first model ID with a token. It checks the vCPU count, thread count and main shard size in `/v1/internal/boot`. After two answers and three streamed completions, a successful run prints `Smoke passed` and stops the VM.

For an interactive session run `make run` or `make run ARGS='--weights /path/to/shards'` for an external directory. Leave it in the foreground. In a second terminal set `KEY` to the token file path printed by the launcher:

```sh
curl -fsS http://127.0.0.1:18084/v1/chat/completions \
  -H "Authorization: Bearer $(cat "$KEY")" \
  -H 'Content-Type: application/json' \
  -d '{"model":"Qwen4-35B-A3B","messages":[{"role":"user","content":"What is 17 + 25?"}],"temperature":0,"max_tokens":16}'
```

A successful request returns JSON with the answer in `choices[0].message.content`. Press Ctrl-C in the first terminal to stop QEMU and remove the temporary boot disk, token and memory file. Your two GGUF files stay in place. No startup service is installed.

## Results

[Three boots, nine streams](results.json) on a Mac mini M4 Pro with 64 GiB, macOS 26.1, QEMU 11.1.4, HVF and six vCPUs. Boots 1 and 3 used `smoke`. Boot 2 used `run` with the same `smoke()` client called separately from the host.

Each time, Qwen4 answered `17 + 25` with `42` and named `Tokyo` as the capital of Japan. We then asked it to count from 1 to 100 three times with the same 55-token prompt, temperature zero and a 64-token output cap.

| Boot | Host to listening | EFI to listening | First stream | Second | Third |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 44.58 s | 39.300 s | 35.92 tok/s | 47.59 tok/s | 47.10 tok/s |
| 2 | 44.62 s | 39.345 s | 37.07 tok/s | 47.74 tok/s | 47.20 tok/s |
| 3 | 45.06 s | 39.750 s | 36.42 tok/s | 47.80 tok/s | 47.19 tok/s |

The [host launcher](m4.py) starts its timer just after spawning QEMU and stops it after reading the complete listening message from QEMU's output. That excludes file checks and staging. The 424 KiB EFI application measures from entry to listening.

The client checks the counting prefix through `10,`, 64 completion tokens and 64 text events. It does not check whether the model reaches 100. After parsing each JSON event on loopback, the client timestamps nonempty `delta.content` values. It divides `completion_tokens - 1` by the elapsed seconds between the first and last timestamps.

Median client-side decode was **47.19 tok/s** across all nine requests. The first stream on each boot was slower than the repeats. This short counting test does not measure terminal task success, long prompts or concurrent agents.

## Inside the guest

| Component | What happens |
| :--- | :--- |
| Boot | A 64 MiB FAT32 volume holds the EFI image, configuration and a 16-byte descriptor. |
| [Main shard](aarch64/baremetal/platform/m4.s) | The launcher asks `cp -c` to clone the 23,664,328,800-byte file and pads the copy to a sector boundary. UEFI Disk I/O reads the copy through a second NVMe controller. |
| [PLE](aarch64/qwen4.inc) | The host copies the 11,520,258,240-byte shard into a sparse memory file. The guest reserves its address range and looks up rows by token history. |
| [IQ4_XS](aarch64/iq4xs.inc) | A NEON decoder expands blocks of 256 weights for TIE's Q8 conversion path. The [test](test_iq4xs.py) compares generated blocks against a Python reference. |
| HTTP | One slot, six vCPUs and 2,048 context tokens by default. The launcher generates a fresh bearer token and forwards a loopback port. Keep this experimental server local. |

QEMU provides 42 GiB of guest RAM. The [guest](results.json) reported 28.76 GiB of loaded weights and 1.11 GiB for the engine. The separate 10.73 GiB PLE file occupies a reserved window within guest RAM. The results do not include total host memory use by virtualization.

The [launcher](m4.py) samples system swap just after starting QEMU. It stops the VM if a sample shows at least 1 GiB of swap growth from that baseline or at least 39 GiB of QEMU RSS. A `kern.memorystatus_vm_pressure_level` sample of 4 or higher also stops the VM. Consecutive samples other than 1 trigger a stop once they span more than five seconds. Sampling can miss brief peaks.

The guest reported `model_check: unverified` and `no MODEL.CRC`. SHA-256 verification takes place on the host before staging.

The [build](Makefile) sets `TFB_PF_MAX=16`. When `g_tok_tpl == 18`, the [chat formatter](aarch64/baremetal/engine/asmllm.s) inserts `Reasoning effort is set to off.` This CPU profile has no MTP acceleration.

## Origins

[Alexey Fateev's llm.asm](https://github.com/alesha-pro/llm.asm) started the project. This edition vendors the ARM64 engine, kernel and networking code from [Jordan Ritter's TIE fork at 179de96](https://github.com/jpr5/llm.asm/tree/179de9607b03fcfbedb39784993a4bad35b02489). TIE already provides [Qwen4 inference](https://github.com/jpr5/llm.asm/blob/179de9607b03fcfbedb39784993a4bad35b02489/docs/QWEN4.md). The M4 work connects the split model to the firmware loader, adds IQ4_XS decoding and provides the Mac launcher.

[MIT](LICENSE) covers the code. Download the weights separately.
