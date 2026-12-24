---
name: RTS Mapper Skill
description: Use the rts-tools mapper_cli CLI to analyze ARM ELF/AXF and MAP firmware builds, report FLASH/RAM usage, sections, symbols, and per-file sizes.
---

# RTS Mapper Skill

Use this skill when the user wants to inspect an ARM firmware build (`.elf`, `.axf`,
`.map`), check FLASH/RAM usage, compare section or object-file sizes, or inspect symbols
using the local `mapper_cli` command-line tool.

## Tool location

The Mapper CLI executable for this installation is:

    {{RTS_MAPPER_EXECUTABLE}}

Invoke it directly from a shell. If that path is missing, check `mapper_cli --version` on
`PATH` and tell the user about the mismatch instead of guessing.

## Commands

Replace `<mapper_cli>` below with the absolute executable path above.

JSON output (default) with ELF and MAP:

    <mapper_cli> --elf build/firmware.elf --map build/firmware.map --format json

Text views:

    <mapper_cli> build/firmware.elf build/firmware.map --format text --view files
    <mapper_cli> --elf build/firmware.elf --map build/firmware.map --format text --view layout

Useful options:

- `--elf <path>` / `--map <path>`: input files; they can also be passed positionally as
  `<elf> [map]`.
- `--format json|text`: output format; `json` is the default.
- `--view all|layout|files`: text view; `all` is the default for text output.
- `--compact`: emit compact JSON without indentation.

`mapper_cli` prints the analysis to stdout and exits `0` on success; failures exit `1`
with the reason on stderr, and usage errors exit `2`. Always check the exit code.

## Workflow

1. Locate the build artifacts. Prefer the `.elf`/`.axf` together with the matching
   `.map` file from the same build directory.
2. Run `mapper_cli` with both `--elf` and `--map` whenever available. If the user only
   supplied an ELF/AXF, check the same build directory for a matching `.map` file.
3. Use JSON output (the default) and parse stdout. Report memory-region usage (origin,
   length, used, free, usage percentage), section and symbol counts, per-file sizes, and
   all warnings from the actual output rather than guessing.
4. Use `--format text --view files` when the user wants a per-file text summary, or
   `--view layout` / `--view all` for sections and memory layout.
5. If the output warns that no map file was loaded, memory regions were inferred from
   ELF sections and may be inaccurate (for example writable initializer sections such as
   `.init_array`). Tell the user and request the missing `.map` file when accurate usage
   matters.
6. Use `--compact` only when a smaller JSON output is needed; default JSON is indented
   for readability.

## Notes

- Typical invocation:
  `mapper_cli --elf build/firmware.elf --map build/firmware.map --format json`.
