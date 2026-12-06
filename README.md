# speedlock

[![Ko-fi: tips welcome](https://img.shields.io/badge/Ko--fi-tips%20welcome-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/antinomicus)

Locks in the tape's varispeed on the OP-1 Field. You found a speed you like with the grey knob (+3, say). speedlock makes it the tape's own: every track's audio is played through TE's own resampler at that speed and written back onto the same tape. The tempo becomes the old tempo times the speed, the speed goes back to +0, and the clips and the loop move with the audio. At +0 the tape then sounds as it did at +3. TE's own undo takes it back.

speedlock is a pack for [open-field](https://github.com/LaP0573/open-field), on an OP-1 Field running **OS 1.7.3** (the original release, `1.7.3+0`).

| | | |
| --- | --- | --- |
| ![the popup: LOCK SPEED +2 / TO 145.9 BPM?](shots/speedlock-ask.png) | ![the work: LOCKING over TE's red progress line](shots/speedlock-working.png) | ![a refusal: CAN'T LOCK / 5-8 IN USE](shots/speedlock-refused.png) |

The pictures are the unit's screen with speedlock on it, taken in an emulator that runs the unit's own firmware (OS 1.7.3).

**It rewrites tape audio.** Back up a tape you care about before its first lock (below).

## Tracks 5 to 8 and `8 tracks`

| What is on the unit | Tracks 1 to 4 | Tracks 5 to 8 |
| --- | --- | --- |
| `8 tracks` **14** or later (the version that offers its maps to other packs, merged in open-field-packs: [#16](https://github.com/LaP0573/open-field-packs/pull/16)) | Locked | **Locked too**, with the same undo |
| `8 tracks` 13 or earlier (the listed one today) | Locked | Never touched. When a clip stands on tracks 5 to 8, the lock **refuses** (`CAN'T LOCK / 5-8 IN USE`) and changes nothing, because tracks 1 to 4 would move away from them |
| No `8 tracks` | Locked | Not there, so not looked at |

So with `8 tracks` 13 or earlier, a tape whose tracks 5 to 8 are empty locks as usual, and a tape that uses them is refused: nothing is lost and nothing goes out of time.

**Without any `8 tracks`, mind a tape that once used tracks 5 to 8.** Their audio stays on the tape, but neither TE nor speedlock can see it. A lock then moves tracks 1 to 4 and leaves tracks 5 to 8 where they were, so when `8 tracks` comes back they are out of time with the rest (TE's undo of the lock puts tracks 1 to 4 back). Their chunks also look free: `8 tracks` keeps its audio at the top of the tape and speedlock writes into the lowest free chunks, so a lock leaves them alone unless the tape is nearly full. TE's own takes without `8 tracks` carry the same risk. Keep `8 tracks` installed while a tape uses tracks 5 to 8.

[What was tested](#what-was-tested) says how this was checked.

## How to use it

1. On TE's tape screen, with the tape stopped, turn the grey (third) knob to the speed you want.
2. **Hold the grey knob down** (0.7 s). A popup in TE's own look and letters asks, for example, `LOCK SPEED +2` / `TO 145.9 BPM?`
3. **Click the grey knob once more** to lock. Any other key, any turn, or six seconds: nothing happens.
4. `LOCKING` shows while it works, over TE's own red progress line (the one TE's tape list shows while it erases a tape). Any key cancels it (`CANCELLED` / `TAPE AS IT WAS`). Then `LOCKED` and the new tempo.
5. **TE's own undo takes it back**: hold the tape key and press `<<`. The speed, the tempo, the loop, the clips and the audio are as before. Redo (tape + `>>`) gives the lock again. This works for TE's seven undo steps, and only until the unit is switched off: TE starts every tape with an empty undo history, so after a start the lock is the tape's for good.

It says no, in TE's words, and changes nothing, when:

| Popup | When |
| --- | --- |
| `CAN'T LOCK` / `STOP THE TAPE` | The tape plays, records, or waits to record |
| `CAN'T LOCK` / `SPEED IS +0` | There is nothing to lock |
| `CAN'T LOCK` / `OVER 220 BPM`, `UNDER 40 BPM` | The new tempo would be outside TE's 40 to 220 |
| `CAN'T LOCK` / `TAPE TOO LONG` | Slowing down would push a clip past six minutes |
| `CAN'T LOCK` / `TAPE IS FULL` | The tape has too few free chunks for the new audio (one 128 KiB chunk for each 0.37 s of each track it writes, and 64 spare) |
| `CAN'T LOCK` / `5-8 IN USE` | A clip stands on tracks 5 to 8 and `8 tracks` 14 is not there |
| `CAN'T LOCK` / `SOUND ON 5-8` | With `8 tracks` 13 or earlier: a piece of tracks 5 to 8 that no clip covers holds sound, and the lock would leave it behind |
| `CAN'T LOCK` / `DISK MODE ON` | The computer has the disk |
| `CAN'T LOCK` / `SYNC IS ON` | MIDI SYNC, or PO SYNC with the link, drives the speed |
| `CAN'T LOCK` / `TAPE IS BUSY` | One of TE's edits runs, the last lock's files are still being written (two seconds), a start's journal is not yet resolved, or the `stretch` pack's journal is on the disk |
| `CAN'T LOCK` / `CLIP TOO SHORT` | A clip would shrink to nothing |
| `CAN'T LOCK` / `NOT NOW` | Anything the pack does not recognise |

## What it does, and why it is safe

TE's tape store is copy-on-write. A tape is 8,192 chunks of 128 KiB. Each of TE's undo records holds four track maps and the clip table, and a reference byte for each chunk says which records hold it. speedlock **never writes a chunk that any record holds**:

1. **The plan**, on the firmware's main loop under TE's tape lock: every condition above, the new tempo, the clips' and the loop's new places, and the chunks to render. One **free** chunk is reserved for each, so TE's allocator passes it by. Nothing on the disk names it yet.
2. **The render**, a small step each pass of the main loop: the old audio is read with TE's own partition read and played through **TE's own 16-tap, 64-phase resampler table** (read from the firmware's memory at run time, never carried in the pack) at the speed. It is written into the reserved chunks. Any key cancels, and the reserved chunks are given back.
3. **A journal**, `user/pf/speedlock/journal.bin`: the old and the new maps, the clips, the tempo, the loop and the speed, written as a temporary file renamed over the old one.
4. **The switch, in one pass** under TE's tape lock: TE's own snapshot (TE's undo point), the new chunks through TE's map setter, the clips moved, the map file saved by TE's own flush; then TE's tempo setter, the speed with TE's own apply, the loop through TE's setters, and TE's save of the tape's settings.

**A power cut** before the switch leaves the old tape whole: the new chunks are free again at the next start. Between the switch and the second of TE's two files, the journal says what the tape must be, and the next start finishes the lock (or, after an undo, takes it back) before anything else touches the tape.

**Undo** is TE's own: the old record still holds the old chunks, so TE's undo brings back the maps and the clips. TE's undo does not know the tempo, the speed or the loop, so speedlock follows it and sets those back, and forward again on a redo. It follows the tape's state, not a key press: up to 16 locks a tape.

**The new tempo** is the old one times the speed TE really plays, rounded to TE's 0.1 BPM and then to an even bar, as TE's own setter rounds it. The audio is resampled by exactly new BPM / old BPM, so the beat grid lands on the music. The pitch then differs from what you heard by about 1 cent at most.

**The sound.** Below 12 kHz the locked tape at +0 matches TE's playback at the speed. Between 16 and 20 kHz it is 4 to 8 dB duller, because TE low-passes the tape at every speed, +0 included, so the locked audio passes TE's filter twice.

## Your first lock

1. **Back the tape up.** In disk mode, copy the tape's folder to the computer. Keep it until you trust the pack.
2. Record a short throwaway take on an empty part of the tape, at +0.
3. Turn the grey knob to +2. Play, listen, stop.
4. Hold the grey knob, then click it: `LOCKING`, then `LOCKED`.
5. The speed shows +0 and the tempo the new BPM. Play: it sounds as it did at +2.
6. Undo (tape + `<<`): +2 again, the old BPM, the take as it was. Redo (tape + `>>`): the lock again.

If anything looks wrong, use TE's undo first. If the unit misbehaves, switch it off and on: at the start the journal finishes or takes back an unfinished lock, and the log says which.

## Install

You need open-field on the unit, on OS 1.7.3. speedlock was tried with base 50, on a unit and in the emulator, and with base 51 in the emulator.

- **The install page** (once speedlock is listed): open [the install page](https://lap0573.github.io/open-field/), tick **speedlock**, and apply.
- **By hand:** download `speedlock.pack`, put the unit in disk mode, copy the file into the folder `packs`, leave disk mode and restart.

To take it off, untick it on the install page, or delete `packs/speedlock.pack` in disk mode. A locked tape stays as it is.

speedlock writes a few lines to the unit's log: one at each start, and a few for each lock (`speedlock: plan: ...`, `... chunk(s) written`, `locked: ...`) and for each undo or redo it follows.

If a pack ever acts up, hold the help key while you switch on: the unit starts without any packs, that one time.

## What was tested

- **On a unit:** the author's own OP-1 Field, with base 50 and about 30 other packs. Earlier versions locked real tapes there from 2026-11-26 on (a lock at -3, a lock cancelled in the middle, TE's undo and redo followed). Version 6, this file, has run on that unit since late November 2026. On 2026-12-01, with `8 tracks` 14: tape 3 locked at -2 (122 chunks written, 90 of them on tracks 5 to 8), undo and redo followed, and the tape played back right by ear. The log had no lock miss, no recovery and no fault. That is everyday use and one checked lock, not a measured test: the measured tests ran in the emulator.
- **In an emulator** of the unit (the author's [op1emu](https://github.com/atticusmas/op1emu), running the unit's own firmware), with `speedlock.pack` itself:
  - a 35-minute soak with the author's 34 packs (`8 tracks` 14 among them) at the unit's timing, in three parts with a restart between each: takes on tracks 1 to 8, locks at speeds up to three detents either way, cancels, TE's undo and redo, other modes. 7 locks (each with tracks 5 to 8), 3 cancels, 12 undos and redos followed; no lock miss, no recovery needed, no fault. Every lock's audio was read back chunk by chunk afterwards: no silent chunk and no jump at a chunk join;
  - each mode on purpose: the tape playing, recording and armed (refused), the loop on and off, a key in the middle of a lock (cancelled, the tape as it was), TE's top and bottom speeds (refused: over 220 BPM, too long) and a low one (locked), and base 51;
  - **With and without `8 tracks` 14** (the unit's set otherwise, base 50): with 14, tape 6 (takes on tracks 5 and 8) locked at -3 with its 25 chunks of tracks 5 to 8; with `8 tracks` 13 (Faust's listed version) the same tape was refused (`5-8 IN USE`) and its tracks 5 to 8 were byte for byte as before; with 13 and with no `8 tracks`, an empty tape with takes on tracks 1 and 2 locked, and TE's undo and redo were followed; with 13, a take on track 5 then made the next lock refuse. With no `8 tracks`, tape 6 locked tracks 1 to 4 (756 chunks written) and left all 20 chunks of tracks 5 to 8 byte for byte as they were; `8 tracks` 14 put back afterwards found them and their clips (at their old places, as the table above says).
  - Earlier, with version 6 (QA.md has the list): 33 power cuts from before the journal through the switch to the journal's removal, each started again, none broken (every chunk of eight tracks bit for bit); lock, undo and redo over eight tracks bit for bit; a 30-minute soak with 12 locks of tracks 1 to 8 and 24 undos and redos followed.
- **On a computer:** the arithmetic and the follow of TE's undo against a model of TE's undo history (1.8 million checks; planted mistakes are caught: `speedlock/tests/run_tests.sh`).
- **Not tested:** MIDI SYNC and the disk mode during a lock (the emulator has neither); a journal that cannot be written.

[QA.md](QA.md) has the details.

## Known limits

- `markers`' marks stay where they were: markers offers no way for another pack to move them. Move them again after a lock, or undo.
- `miditracks`' notes are not moved.
- The clips' crossfade paddings keep their old audio. TE uses them only at a later edit's edges.
- TE's own save of the tape's settings moves the metronome's level a step. TE does the same at any loop key.
- Holding the grey knob with HELP held, over `markers`' arrange view, still opens the popup. It does nothing unless you click again.
- speedlock changes one place of the firmware. Another pack that changes the same place cannot load beside it: the loader leaves one of them out. No listed pack is known to clash.

## Size

| | |
| --- | --- |
| `speedlock.pack` | 46,035 bytes, version 6 |
| SHA-256 | `d18faeb40e507584a85aa1d846d13e4ad35746f49f0e50a33142fb563090cde9` |
| Pack room on the unit | 45,452 bytes (body 30,652 + lists 14,800) |
| Working memory | 799,744 bytes, asked of the base at the start |
| Places of the firmware changed | 1 |

## For pack authors

speedlock calls `8 tracks`' four names `op1f_ext_api`, `op1f_ext_map`, `op1f_ext_quiet` and `op1f_ext_put` when they are there (they are weak: without them it behaves as the table above says). It offers no names of its own. Its journal is `user/pf/speedlock/journal.bin`; it is there only between a lock's switch and the moment both of TE's files hold the lock.

## Building

[BUILDING.md](BUILDING.md) says how. In short, with open-field cloned beside this repository:

```bash
python -I build.py --open-field ../open-field
```

## Credit

open-field, its base, its loader and its build tools are Faust's ([LaP0573/open-field](https://github.com/LaP0573/open-field), MIT). `build.py` is adapted from the build of Faust's [open-field-packs](https://github.com/LaP0573/open-field-packs) (MIT). Tracks 5 to 8 are locked through the names that `8 tracks` 14 offers, built on Faust's `8 tracks`.

## License

MIT: see [LICENSE](LICENSE).

Not affiliated with Teenage Engineering. "OP-1" and "OP-1 Field" are Teenage Engineering's names, used here only to say which instrument speedlock runs on. No Teenage Engineering firmware, firmware bytes or unit files are in this repository or in `speedlock.pack`. The popup is made on the unit from its own pictures by picture instructions, and the resampler's table is read from the unit's memory at run time: the pack carries no picture, letter or table of TE's. The screenshots in `shots/` are pictures of the unit's screen with speedlock on it.
