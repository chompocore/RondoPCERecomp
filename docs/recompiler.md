# HuC6280 -> C recompiler

## Overlays
Rondo loads code into Super CD RAM banks ($68-$7F) per game mode/stage, and also copies code blocks between banks
with its own CPU loops. A bank's *version* is identified by an FNV hash of its 8 KB contents (bytes listed in
`tools/volatile.txt` are zeroed for hashing: runtime-patched jump vectors and the whole RAM bank $F8).
A bank is re-hashed lazily after a BIOS bulk load or after the CPU writes over an already-executed instruction.

The trace harness records, per bank version, a snapshot (`bank_BB_HASH.bin`) and an executed-instruction bitmap
(`cov_BB_HASH.bin`). `tools/ovl_merge.py` merges runs.

## Translation (`tools/recomp.py`)
- One C function per bank version: `int N_BB_HASH(cpu6280 *c, int budget)`.
- Only executed instruction starts are translated; each becomes a case label (resume point).
- Straight-line code falls through; any taken branch / jump / call / return sets `c->pc` and goes to `top`,
  which checks: cycle budget, pending interrupts, the code window still maps this bank, and the overlay epoch.
  Anything else returns to the dispatcher (interpreter takes over for one instruction or more).
- Kept interpreted: BIOS HLE traps ($FB), bytes in volatile.txt, banks $00 (BIOS stubs) and $F8 (RAM).
- SET (T flag) is handled locally: the following ALU op is emitted in both forms.
- Block moves call the shared `cpu_block`; ALU helpers (`cpu_adc/sbc/cmp`) are shared with the interpreter.

## Verification
`PCE_NATIVE=1 PCE_DIFFTEST=N`: every Nth native call is replayed on the interpreter from a full machine snapshot;
CPU registers, RAM, CD RAM, Super CD RAM, VRAM, VDC registers and palette are compared.
2026-11-13: 3 random-play seeds x 40,000 frames, 271,692 checks, 0 failures, 99.9% of instructions native.

### Lockstep check (every native call)
`PCE_NATIVE=1 PCE_LOCKSTEP=1 pcerun ...` runs a second, interpreter-only machine beside the native one. Each line,
the native machine logs what it did (a native call of k instructions, or one interpreted step); the shadow machine
then replays the same line, stepping each native call instruction by instruction with interrupts held off (the
native code takes none inside a call), and compares registers after every call, RAM after every line, and CD RAM,
Super CD RAM, VRAM, VDC registers, palette and CPU state after every frame. No snapshots, so it runs at several
hundred frames per second. The shadow writes, per bank version, `tcov` (instructions checked as native, keyed by
the translation that ran), `icov` (interpreted), `fcov` (call, jump-table and interrupt targets) under
`OUT/shadow/ovl/`.

`tools/func_report.py DATA.iso SYSCARD.pce RUN...` splits every translation into functions (static JSR/BSR targets
in the bank's window plus targets seen at run time; code reachable from no entry forms its own piece) and gives
each one a status: FULL (every instruction checked as native), PARTIAL (ran and checked, some paths not reached),
NOT-RUN (translated from earlier recordings, not reached by these runs), STATIC-ONLY (discovered code never seen
running), INTERPRETED, or HLE (System Card calls the player replaces with C). It also lists instructions that ran
outside any translation. `tools/recipe_add.py` adds such instructions to their recipe entries;
`tools/recipe_merge.py` adds everything a set of lockstep runs found, including new bank versions, and completes the
translation the player would pick when several match the same bank image.

Overlapping instruction streams (a jump into the middle of another instruction) are translated as separate
labels; straight-line code only falls through when the next label in the output is the next instruction.

## Full native coverage (0.6.x)
- **System Card**: its banks are translated from the user's own dump (recipe `R` lines). Entry points the HLE
  handles (`g_bios_icept`) exit native code so the HLE still runs them. Only calls that drive the CD unit, the ADPCM
  chip or the backup RAM (IDs 0-29) and the reset vector are replaced; all others, and the interrupt handlers, run the
  ROM's own code.
- **Direct test** (`harness/fntest.c`): starts native code at every translated instruction with random registers, zero
  page, stack and bank mapping, replays it on the interpreter and compares the whole machine and the cycle count. It
  needs no gameplay. Get the bank images with `RONDO_KEEP=DIR python3 tools/gen_from_disc.py DISC.iso OUT SYSCARD.pce`,
  then link `fntest.c` like `pcerun` but without `pcerun.c` and `pce.c`, and run `fntest DIR DISC.iso SYSCARD.pce 64 14`.
- **Code in RAM** (bank F8) and **statically discovered code**: the opcode byte is checked live and every
  operand is read live, which is exactly what the interpreter would execute. A wrong guess or rewritten code just
  falls back to the interpreter for that instruction.
- **Self-modifying code**: patched operand bytes (`tools/volatile.txt`) are read live; a patched opcode is checked
  live; after any store, native code leaves if the store changed translated code (`g_ovl_epoch`). Writes of an
  unchanged value no longer count as code changes.
- **Instructions crossing a bank end** read their trailing operand bytes from the next window, live.
- **Static discovery** (`tools/discover.py`, recipe 5th field): from recorded instructions it follows untaken
  branches, fall-through paths and in-bank JSR/JMP targets (the bank's window is inferred from recorded calls).
  Discovered code never marks bytes as code for SMC detection, so data writes can't be mistaken for code changes.
- `tools/rekey.py` re-hashes recorded overlays after `volatile.txt` changes.
- **CD unit test mode** (`PCE_LLE=1`, `harness/cd_unit.c`): a register-level CD unit (SCSI bus, drive commands, ADPCM
  chip with DMA, fader, backup RAM), so the System Card's own CD and ADPCM code runs instead of `bios_hle.c`. Loading is
  slower, because the ROM copies every byte itself. Use a `.cue` image: the ROM needs the track list.
- **Static search** (`tools/discover.py`): follows branches, calls, jump tables (`LDA t,Y / STA z / LDA t+1,Y / STA z+1 /
  JMP (z)`, the push / RTS form, `JMP (t,X)`) and, in `tools/recipe_merge.py` with `RONDO_ALL=1`, entries from other
  banks. Finds may overlap each other but never recorded code; all are translated with a live check of their bytes.
