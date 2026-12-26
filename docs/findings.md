# Findings

## Disc (JP, trurip, MD5 d53b06ce6cb60ae5891806904dced7f6)
- 22 tracks: 1 audio (warning), **2 data** (10,149 sectors), 3-21 audio (CD-DA music/voice), 22 data = exact copy of track 2.
- Track 2 INDEX 01 = absolute LBA 3890 ($F32). Game tables store absolute LBAs and subtract $000F32 before CD_READ.
- IPL (LBA 1): load 1 sector from LBA 2 to $3000, MPR2-6 = $80-$84, jump $3000.
- Loader: CD_BASE x2, EX_GETVER; System Card 3 -> EX_MEMOPEN (Super CD RAM base bank $68 in $DB),
  then a 5-byte-per-entry directory at $312F drives CD_READ into SCD RAM banks. Main program at bank $69 ($4000).

## Runtime structure
- Game installs its own VDC IRQ ($2202 -> $4177) and timer IRQ ($2204 -> $4297, RTI only); irq_m = $06.
  The whole game runs from the VDC interrupt; the main thread is `JMP $4174` forever.
- IRQ1 handler reads VDC status: RR (raster) path first via jump table at $44E9 indexed by $3F31, then VD (vblank).
- Joypad via EX_JOYSNS each frame; game reads joytrg ($222D) and joy ($2228).
- Backup RAM: one entry "X DRACULA X" (12-byte name at $6C9A), 144 bytes at $7D00.
- ADPCM RAM (64 KB) is used as extra storage: AD_TRANS (CD->ADPCM), AD_READ (ADPCM->CPU, 16 KB chunks) for stage data.
- Konami logo, intro, title, file select, name entry, slot menu and Stage 0 (Prologue) all run on the HLE BIOS.

## BIOS calls used (static scan of track 2)
cd_read, cd_pause, cd_fade, cd_reset, cd_base, cd_subq, cd_exec, cd_seek, cd_stat, cd_play, cd_search, cd_contnts,
ad_reset, ad_stop, ad_read, ad_cplay, ad_stat, ad_trans, ad_play, bm_read/write/delete/free/format,
ex_getver, ex_memopen, ex_rcroff/rcron, ex_getfnt (kanji font, needs real ROM), ex_setrcr, ex_sprdma, ex_vsync,
ex_scrsiz, ex_irqon, ex_dspoff/dspon, ex_satclr, ex_setvec, ex_setred/setwrt/setdma, ex_bgon, ex_spron, ex_joysns,
ex_rnd, ex_scrmod, ex_imode, ex_colorcmd, ex_dotmod, ex_bcdbin, ma_mul8u/mul8s/div16s/sqrt/sin, psg_driver, grp_bios.

## Open items
- ex_getfnt: prologue text uses the System Card kanji font -> needs the real BIOS ROM (or a font dump).
- Raster split a few lines off in the carriage cutscene (VDC timing / BYR latch).
- CD-DA and ADPCM audio not rendered yet (calls are logged).

## Save record ("X DRACULA X", 144 bytes) - slot 1 layout found so far
- +$01 slot used; +$15..$1C name (char codes, "A" = $21).
- +$02..$05 and +$07..$0A: stage progress (main / alternate route). Setting one of them selects the stage
  Game Start loads (e.g. $02=1 -> castle bridge, music track 9; $02=2 -> track 10; $03=1 -> 13; $03=2 -> 14).
- +$1F..$21 money (BCD). +$24 = 01 after the Prologue.
- Coverage warps: copy a System Card save made on your own console/disc into OUT/bram, patch one byte, route "7600:08,7606:00,7900:01,7904:00,8100:01,8104:00".

## Coverage 2026-11-13
65 bank versions, 41,695 executed instruction addresses (Stage 0-1 random play + 16 stage-save warps).
Difftest on 8 stage saves x 30,000 frames: 423,762 checks, 0 failures, 99.9-100% native.

## Invincibility / boss coverage 2026-11-13
- Player health: $2098 (max $5C), HUD copy $2099. `PCE_POKE=8400-99999:2098=5c` keeps Richter alive.
- 8 saves x 60,000 frames invincible random play: castle interiors, skyline bridge, dungeon, cave, balcony, giant-bat boss.
- Totals: 46,929 executed instruction addresses in 65 bank versions; 46,722 translated, 0 bails.
- Difftest (same 8 saves, native, invincible): 567,589 checks, 0 failures, 99.9-100% native.
- The "raster split" in the carriage cutscene is the game's intended portrait-to-carriage wipe, not a bug.

## Later stages 2026-11-13
- Stage byte values: $02 = 1/2-3/4-6/8 -> music 9/10/11/12; $03 = 1/2-3/4-6/8 -> 13/14/15/6; $04 = 4-6 -> 16.
- Totals: 65,361 executed instruction addresses in 95 bank versions; 65,147 translated, 0 bails.
- Difftest on 8 saves x 40,000 frames (invincible): 380,228 checks, 0 failures, 100% native.

## Raster IRQ below the picture (fixed 2026-11-15)
The cave/water stages split palette 0 (Richter) mid-frame: at the water line the game saves the palette by
reading CRAM back and fills it with blue ($007); a second raster IRQ at RCR=$121 - inside vertical blanking,
below the 224 visible lines - restores it. The VDC raster counter keeps running through blanking, so RCR must
be compared on every line, not only visible ones. Before the fix Richter stayed blue after entering water stages.
Debug aids added: PCE_VCELOG=1 (writes to sprite palette 0 with PC), PCE_WATCH=addr (RAM writes with PC).

## Overscan colour when the BG layer is off (fixed 2026-11-15)
With CR bit 7 (BG enable) clear, the VDC outputs colour $100 (sprite palette 0, entry 0 = overscan colour), not
CRAM[0]. Stage 1 (burning town) has a dark red backdrop (CRAM[0] = R3) and a black overscan colour; screen-to-screen
transitions disable the BG, so the old renderer flashed red. Lines outside the active display also use $100.

## Final stage, Dracula, ending 2026-11-27
- A save with every stage cleared (+$02..+$0A = $FF) starts on the keep staircase. Route from 8400:
  `8500:80,9000:90,10000:10,10400:80,11000:81,11010:80,11200:20,11400:80` reaches the throne room.
- Dracula's health: $32B8 (max $5C), display copy $2742. `PCE_POKE=12500-9999999:32b8=01` + random play
  reaches the second form, his defeat, the ending cutscenes, credits (CD track 20) and THE END.
- Music: the game pre-seeks the next song with cd_search (BH bit 1 clear = pause there), then starts it with
  cd_play (MSF start). Dracula's theme is track 18. The HLE now implements cd_search, cd_play start type $C0
  (= from the current position) and search-only plays as the System Card does; no audible change in tests. Music table: bank 6A $1250, 6 bytes per song (MSF start/end);
  index $FF = no CD music (PSG music, e.g. the green hall from +$04/+$09 = $01).
- CD tracks never reached so far: 17, 19, 21 (music table entries 3, 13, 19).

## Stage 6/7, deaths 2026-11-27
- Save bits per byte: bit 0 and bit 2 select stages (+$02: 1->track 9, 2->10, 4->11, 8->12; +$03: 1->13, 2->14,
  4->15, 8->6; +$04: 1->Stage 6 (PSG music, no CD track; giant bat boss), 4->16; +$05/+$0A bit 0 -> final stage).
- Boss health is $32B8 for every boss tried. Poking it to 1 on Stage 6 beats the bat, then Shaft's revived-boss
  rush plays CD track 17 ("Den").
- Death/game over: `PCE_POKE=9000-9999999:2098=01` (no invincibility) covers dying, lives lost and continue paths.
- Still unreached: CD tracks 19 and 21; Maria.

## Maria 2026-11-27
- Zero-page $9F is the player character (0 Richter, 1 Maria); the stage-clear routine uses it to pick the save
  array (+$01..+$05 Richter, +$06..+$0A Maria; +$0B..+$14 maiden flags, summed into the completion %).
  `PCE_POKE=8150-9999999:209f=01` plays any stage as Maria. Maria's ending plays CD track 21.
- Maria's code first ran ~10% interpreted. Banks whose data (not code) differed per run kept getting new hashes;
  the player now matches a translation by its code bytes when the whole-bank hash is new (`native_match_code`).
- Stage 6 (+$04 bit 0) is the NES-boss rush; its music is CD track 17. CD track 19 is still unplaced.
- Track 19 (music entry 13) is played by the cutscene script interpreter (script command -> JSR $40E4), not by a stage table; likely a scene not yet triggered.
- Cutscene script: opcode table in bank 6B ($87F0 lengths, $8827 handlers); opcode 8 [08 tlo thi n] plays
  music entry n. The only script with n = $0D (CD track 19) is at data sector $25D3, just before Richter's
  ending block ($25FF..$267F; Maria's is $2687..$2707), so track 19 likely belongs to another ending variant.
  The all-stages and 100%-maiden saves both gave the track-20 ending.

## Chained play 2026-11-27
- Starting from the Prologue with invincibility + one-hit bosses, random play clears stages and moves on by itself
  (Prologue -> Stage 1 -> stage-clear tally -> Stage 2/2'). The tally screen and stage transitions were the last
  big interpreted area (~300M instructions in one run); now recorded.
- Endings: all-stages and 100%-maiden saves both load Richter's ending block ($25FF..), so the track-19 block
  ($25D3) is chosen by something else (not the save's maiden flags).
- Wine 9 aborts at startup in this container (double free), so Windows builds can't be smoke-tested here.
- Ending selection: the Dracula-defeat cutscene script's opcode 0 [00 t t n] stores n in $3C88 (69:551F);
  6C:801F/8151 turns it into a scene list via the table at $9802 and loads the ending package (directory in
  bank 6A at $7687: 5-byte entries [script ptr lo/hi, LBA+$0F32 lo/mid/hi]). The third ending's entries are
  $769B (LBA $2577) and $76A0 (LBA $25D3, the track-19 script). Poking $3C88 alone does not switch it.
- Ending packages (bank 6A directory at $7687, pairs of [script ptr, LBA]): Richter $25FF+$265B (handler $7780),
  Maria $2687+$26E3 (handler $76D9), third $2577+$25D3 (handler $76D9, Maria's). Ending scripts on disc start
  with `00 00 00 00 01 00 00 00 08 00 00 nn`: $25D3 (nn = $0D, track 19), $25F3 (21), $267C (20), $2704 (21).
  Correction (0.7.0): $2577+$25D3 is not an ending but a one-time scene after stage $8A, see below.

## Function-by-function check 2026-12-17 (0.6.8)
- Lockstep shadow machine (`PCE_LOCKSTEP=1`) replayed every native call of 57 runs (boot, prologue, chained play
  150k frames, all 16 stage saves as Richter / as Maria / with one-hit bosses, deaths, Dracula + endings as both
  characters, 100% save): 715.6M native calls, ~61 billion instructions, 0 differences, 0 interpreted.
- `tools/func_report.py`: 3,670 distinct functions; 1,942 fully checked, 662 partly (some paths not reached),
  939 translated from earlier recordings but not reached by this suite, 101 static-only, 26 System Card calls
  handled by the HLE, 0 interpreted.
- Found by the check: 18 instructions in three bank versions ran outside their translation (6B_36935E52 $186D,
  70_0D86D052 $06B0, 70_FEFC1107 $008C); added with `tools/recipe_add.py`. The last one is an overlapping
  instruction stream, which exposed a recompiler fall-through bug at 71 overlap spots (fixed).
- The old snapshot difftest re-raised interrupts the native code had acknowledged during its replay (fixed with a
  CPU flag that holds interrupts off instead).

## Coverage push 2026-12-25 (0.6.9)
- Stage packages by disc sector: prologue $251, Stage 1 $5C1, then $7D1 $931 $A91 $BF1 (save +$02 bits 0-3), $D51 $EB1
  $1011 $1173 (+$03 bits 0-3), $12D1 (+$04 bit 0), $1611 (+$04 bit 2), final $18D1 (+$05 bit 0). Other bits fall back to
  the prologue. Stage 1 and the $13F0 package can't be warped to: $13F0 loads after Stage 6 is played on.
- Suite 2 (24 lockstep runs: chained play as Maria from the start, chained play with a new seed, every valid stage start
  for 120k frames with one-hit bosses as both characters): 1.06 billion native calls, 0 differences. It found 431
  instructions in five bank versions with no translation (6C_671A7639 alone 317, from Maria's prologue/Stage 1); added.
- After the rerun: 0 interpreted, 0 outside any translation. Distinct functions 3,729: 2,405 full, 660 partial,
  541 not reached, 97 static-only, 26 HLE.

## Every loadable stage 2026-12-25 (0.7.0)
- Package loader: 6A:$6FD8 (A = index), directory at 6A:$74D1, 5 bytes per entry [LBA+$0F32 lo/mid/hi][script ptr].
  Script: 00 b4 b5 b6 maps banks ($68 + b) at $8000/$A000/$C000; 01/02/03 off n loads n sectors to $8000/$9000/$9400;
  $80-$83 are unpack/copy steps; $C0 lo hi jumps; $FF ends.
- Stage ID $81 -> directory index: $74B1+n (IDs $00-$10), $74C2+n (IDs $80-$8E). Selector 6A:$6CA6: after stage n comes
  ($80|n)&$FE, plus 1 when $8C >= 5. IDs with bit 6 set load stage n directly.
- IDs $83-$8A and $8E (code from sectors $71D $87D $9DD $B3D $C9D $DFD $F5D $10BD $16BD) were missing from every earlier
  recording, so up to 0.6.9 they ran partly interpreted (92-96% native, results identical).
- The "third ending" ($2577+$25D3, CD track 19): 69:$5229 loads it after stage $8A when save slot byte $7D25 is 0, and
  69:$5483 then sets that byte. The game continues with stage $0C.
- Scenes chosen by $9A bit 1 (69:$528C): directory entries $02/$03 and $0A-$0F, by stage ID (4, 7, 9, other).
- Forcing boss health ($32B8) to 1 in stage $85 crashes the game's own code, on the interpreter too.
- Bank tracking fix: writes to bytes that never ran did not re-identify a bank, so new code was filed under the old version.
- Final check (124 lockstep runs: every stage as both characters, boss fights, deaths, scenes, chained play): 2.94 billion
  native calls, 0 differences; 177,958 of 245.7 billion instructions interpreted. Over the last four suites (406 runs)
  134,463 of 184,276 translated instructions were checked as native; the rest was not reached. 90 instructions seen in
  the final suite are still outside any translation (70_BED88F29, 70_8F200E21, 6E_27A84C29, 70_0D86D052).

## Complete translation 2026-12-26 (0.8.0)
- Final suite (124 lockstep runs, new random input): 246.1 billion instructions, 3.00 billion native calls checked, 0
  differences, **0 instructions interpreted**. Outside native code remain only the 16 System Card calls that drive the CD
  unit, the ADPCM chip and the backup RAM, and the reset.
- Direct test (`harness/fntest.c`): 284,775 of 284,792 translated instructions run from random states and compared with
  the interpreter (registers, all memory, video, cycles): 0 differences in 13.7 million runs. The other 17 are those
  entry points.
- Generator bug found by it: CSL and CSH counted themselves twice (3 cycles too many).
- The static search guessed the wrong 8 KB window for some banks and did not follow jump tables. From one run's recording
  it now finds 98,567 instructions that other runs executed, misses 7,515, and contradicts what ran once.
- System Card calls from ex_getver ($E05A) on, and its interrupt handlers, now run the ROM's own code. The C versions
  differed: ex_dotmod and ex_satclr did nothing, ex_scrmod, ex_scrsiz, ex_setvec, ex_joysns and ex_memopen left out side
  effects. Pictures of the intro, menus and two stages are identical before and after.
- The remaining C calls were compared with the ROM's code on a register-level CD unit, from random states. Fixed: cd_fade
  $A/$E fade the ADPCM channel, not the CD (Rondo only uses $C); bank transfers (cd_read, ad_read, ad_write modes 2-6) no
  longer leave the bank mapped; return values of ad_stat, ad_stop, ad_reset and cd_fade; bm_read stops at the end of the
  file; bm_delete reports a missing file. Known difference: cd_base's A register, and bm_free always answers 1792 bytes.
- Original race: until frame 9 (117 with the ROM's own CD code) the game uses the System Card's vblank handler, which
  restores the VDC register from $F7, while the game keeps its own copy in $4F. An interrupt between selecting MAWR and
  writing it shifts a VRAM copy by one word. Later the game uses its own handler.
