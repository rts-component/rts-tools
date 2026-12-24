---
name: RTS Flasher Skill
description: Use the rts-tools Flasher_cli to verify, program, or erase target flash via J-Link or DAPLink; ask the user for probe type and J-Link chip model on first hardware use.
---

# RTS Flasher Skill

Use this skill when the user wants to verify firmware against a connected target,
program firmware to target flash, or erase target flash using the local `Flasher_cli`
command-line tool.

## Tool location

The Flasher CLI executable for this installation is:

    {{FLASHER_CLI_EXECUTABLE}}

Invoke it directly from a shell. If that path is missing, check `Flasher_cli --version`
on `PATH` and tell the user about the mismatch instead of guessing. Do not use the GUI
or another flashing tool as a substitute.

## Commands

Replace `<Flasher_cli>` below with the absolute executable path above.

Program and verify firmware:

    <Flasher_cli> program --firmware firmware.hex --flm flash.FLM --probe jlink --device GD32C231F8P6TR --speed 4000

Erase the whole flash:

    <Flasher_cli> erase --flm flash.FLM --probe jlink --device GD32C231F8P6TR --speed 4000

Verify firmware against target flash:

    <Flasher_cli> verify --firmware firmware.hex --probe jlink --device GD32C231F8P6TR --speed 4000

Useful options:

- `--probe jlink|daplink`: probe type; pass what the user specified. `jlink` is the CLI
  default, but do not rely on it without asking.
- `--device <name>`: J-Link chip/device name; required for J-Link.
- `--flm <path>`: Keil FLM flash algorithm; required for `program` and `erase` on
  J-Link unless the user explicitly chooses `--jlink-commander`. DAPLink/OpenOCD uses
  the configured flash algorithm instead. `verify` does not normally need an FLM.
- `--bin-address <addr>`: load address for `.bin` firmware (CLI default
  `0x08000000`); `.hex`/`.elf`/`.axf` carry their own addresses. Ask the user when the
  `.bin` address is not known.
- `--ram-address <addr>` / `--ram-size <size>`: RAM settings for the flash algorithm
  (defaults `0x20000000` / as needed).
- `--speed <kHz>`: SWD clock in kHz (default `4000`).
- `--jlink-commander`: use J-Link Commander's built-in flash download; only when the
  user requests it or no FLM is available and the chip is supported.
- `--no-run`: do not reset and run after programming/verifying; keep the default behavior
  unless the user asks to leave the target halted.
- `--timing`: print per-phase timing measurements for diagnostics.

`Flasher_cli` prints log lines to stdout, ends with `Done: ...` and exits `0` on
success; failures exit `1` with the reason on stderr, and usage errors exit `2`. Always
check the exit code.

## Hardware workflow

1. **Before the first hardware operation in the conversation** (including the first
   program, erase, or verify), ask the user explicitly:
   - which debug probe type to use, such as `jlink` or `daplink`;
   - for J-Link, the chip/device model name expected by J-Link (for example
     `GD32C231F8P6TR`).
   Do not assume the CLI default `jlink` probe and do not infer the chip model from the
   firmware/ELF filename or metadata. Wait for the user's answer. Once the user has
   provided the probe type and chip model in the conversation, reuse them for subsequent
   operations in that conversation unless they change.
2. Determine the remaining required arguments before running a command:
   - `firmware`: path to `.bin`, `.hex`, `.elf`, or `.axf` (not needed for `erase`).
   - `flm`: locate a matching `.FLM` in the project if present, but ask the user when it
     is ambiguous or missing.
   - `bin_address`: ask the user if a `.bin` address is not known.
   Ask for any missing hardware details instead of inventing them.
3. No separate confirmation is required before `program` or `erase`: once the hardware
   arguments are known, run the requested command directly. Do not ask the user to
   confirm the write or erase operation again.
4. For write operations, pass the `flm` path explicitly when available. Use
   `--jlink-commander` only when the user requests it or no FLM is available and the
   chip is supported by J-Link Commander.
5. `program` programs and verifies firmware; run a separate `verify` when the user asks
   or when re-checking. Keep the default run-after behavior unless the user asks to leave
   the target halted.
6. For long operations, run the command with sufficient timeout and report important
   output lines. Report the actual exit code, `Done:` line, and error output. Never
   claim the target was programmed, erased, or verified unless the command exited `0`;
   if it fails, show the actual error.

## Safe defaults

- Ask the user for probe type and chip model before the first hardware operation; never
  silently accept the CLI default probe or guess the chip model.
- After the user provides J-Link details, typical settings are `--probe jlink
  --speed 4000`; for `.bin` also verify `--bin-address` (default `0x08000000`) with the
  user.
- Use `--timing` only when diagnosing slow operations.
