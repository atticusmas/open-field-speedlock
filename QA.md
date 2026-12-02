# What was tested, and how

Everything below ran in an emulator of the OP-1 Field, [op1emu](https://github.com/atticusmas/op1emu), which runs the unit's own firmware (OS 1.7.3+0) with open-field's loader. Each run counted ran to its end (op1emu's verdict `RUN-OK`); a run that did not finish counts as a failure.

A test in an emulator is not a test on a unit. What ran on a unit is in the README, under "What was tested".

## The release soak (2026-12-01, this repository's `speedlock.pack`, SHA-256 `d18faeb4…`)

**The set:** the author's unit as it stood that night, 34 packs (`8 tracks` 14, `markers`, `stretch`, `save mod`, `vtape`, `lanes`, `meter` among them), base 50 as the unit runs it. Every start ran all 34 and left none out. The emulator ran at the unit's timing (`--timing unit`), on a tape whose tracks 5 and 8 hold takes, with tones on the line input.

**The soak:** three segments of 11 to 13 minutes on one disk, each starting from the disk the last one left (a restart: TE's undo history is empty again, the locks are the tape's for good). The input is seeded (seeds 3301, 3302, 3303). A cycle: a track picked (1 to 8), a take from the line input, played back, the speed turned (up to three detents either way), the grey knob held, then mostly a click (a lock), sometimes another key (no lock), sometimes a key while it renders (a cancel); then mostly TE's undo and redo; around it notes, other modes and TE's tempo.

| Segment | Result | Locks | Tracks 5-8 chunks locked too | Cancelled by a key | Not confirmed | Refused | Undos and redos followed |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | RUN-OK 650.1 s; 236 of 236 events | 3 | 43, 52, 32 | 1 | 1 | 0 | 4 |
| 2 | RUN-OK 793.6 s; 220 of 220 events | 2 | 30, 31 | 1 | 0 | 2 (`OVER 220 BPM`) | 4 |
| 3 | RUN-OK 630.7 s; 202 of 202 events | 2 | 36, 40 | 1 | 0 | 1 (`OVER 220 BPM`) | 4 |

Each lock rendered 778 to 987 chunks. No fault, assert or error line; 0 lock misses and 0 recoveries. speedlock's frame call took at most 36 ms (in the frame that shows the work); 1 late audio block in all (1.5 ms, segment 3). The OS heap's free top: 7,917 → 7,736 KiB (least 7,478), 7,909 → 7,533, 7,901 → 7,589.

**The modes it crosses** (the soak above, plus these runs):

| Mode | Run | What it did |
| --- | --- | --- |
| The tape playing, recording, armed (shift + REC) | `sl6rc-modes-8t14`, `sl6rc-modes-no8t` | `STOP THE TAPE` each time; nothing changed |
| The loop off, a lock, a key while it renders | the same | Cancelled after 47 chunks; the reserved chunks given back; the tape as it was |
| The loop on, a lock, undo, redo, undo | the same | Locked; each undo and redo followed (tempo, speed, loop); then two more locks at other speeds |
| TE's top speed | `sl6rc-extremes` | `OVER 220 BPM` (the tape is at 173.7) |
| TE's bottom speed | `sl6rc-extremes` | `TAPE TOO LONG` |
| A low speed just above it (173.7 → 82.0 BPM) | `sl6rc-extremes` | Locked, tracks 5-8 too; undo followed |
| `8 tracks` 14 | most runs | Tracks 5 to 8 locked with tracks 1 to 4 |
| `8 tracks` 13 (Faust's listed version) | `sl6-8t13-tape6`, `sl6-8t13-empty` | Tape 6 (takes on 5 and 8): `5-8 IN USE`, its tracks 5-8 byte for byte as before. An empty tape with takes on tracks 1 and 2: locked, undo and redo followed; a take on track 5, then `5-8 IN USE` |
| No `8 tracks` | `sl6-no8t-tape6`, `sl6-no8t-empty`, `sl6rc-modes-no8t` | Tape 6: tracks 1 to 4 locked (756 chunks), the 20 chunks of tracks 5 to 8 byte for byte as before; `8 tracks` 14 put back found them and their clips (`sl6-no8t-tape6-b`). An empty tape: two locks, undo and redo followed |
| Base 51 | `sl6-base51` | Two locks, undo and redo followed, tracks 5-8 locked too |

**The gates.** speedlock's counters are in its log line `version 6 runs: N main-loop passes, N lock miss(es), N follow(s), N recovery(ies)`, and its holds and cancels have lines of their own.

| Counter | Count | Why |
| --- | --- | --- |
| lock misses | 0 in every run | |
| recoveries (a journal finished or taken back at a start) | 0 in every run | No power cut was made in these runs; the earlier sweep below made 33 |
| `cancelled (-1: a key) ... the reserved chunks given back` (a warning line) | 1 a soak segment, 1 a modes run | The input pressed a key during the render on purpose: the README's cancel |
| `not confirmed` | 1 in soak segment 1, 1 a modes run | The input pressed another key at the popup on purpose |
| refusals (`OVER 220 BPM`, `STOP THE TAPE`, `TAPE TOO LONG`, `5-8 IN USE`) | as in the tables | Each shown in TE's popup at the gesture, in the case the input made on purpose |
| `8 tracks did not take ...` | 0 | |
| late audio blocks | 1 in 35 minutes | The set's own (1.5 ms) |

## The locked audio

**At the chunk joins** (`lock_audio_scan`, in the author's workspace): every track of the tape is read as the unit plays it, chunk by chunk, after each run, and checked for a chunk of silence inside sound and for a jump at a chunk join (a step over 16 times the larger of the two median steps of the 256 frames on either side, and over -42 dBFS). Before use it was shown to catch a planted silent chunk, a planted spike and a planted step at a join. Results: no finding in any locked tape (the three soak segments, the two modes runs, the extremes run, the listening run, and the three tape-6 runs with and without `8 tracks`). A first version of the check, which took one median over both sides, flagged one join in soak segment 1: the music there falls from loud to quiet at that join, with no step larger than its neighbours'; the scan above judges each side apart.

**The sound** (`audio_check`, on the listening run `sl6rc-listen`: tape 6 played at -3 by TE, then locked and played at +0): no hard jumps, no block-rate buzz, no polarity flips; the level within 0.03 dB (RMS 0.1133 against 0.1136). Its tail check (meant for an engine's note decays) flags the tape's own music: it flags TE's own playback at -3 of the same passage too, before any lock.

**The owner's listen.** `lock A.m4a` (TE's playback at -3) and `lock B.m4a` (the lock at +0), from that run, wait for the author's ear before this build is called a release candidate.

## Earlier, with the same file (2026-11-27)

- 33 power cuts by instruction count, from before the journal through the switch to the journal's removal, each followed by a start: none broken; every chunk of eight tracks bit for bit; a clip of tracks 5-8 that `8 tracks`' loader dropped after a cut put back by the journal.
- The old tape with the lock's journal and its tempo moved: version 5 rolled it into the lock, version 6 leaves it.
- Lock, undo and redo over eight tracks, bit for bit.
- A 30-minute soak at the unit's timing: 12 locks of tracks 1 to 8, 24 undos and redos followed, no fault.

## On a computer

```bash
sh speedlock/tests/run_tests.sh [TABLE.bin]
```

The arithmetic against the computer's own 64-bit integers and floats, the resampler against an exact sum, and the follow of TE's undo against a model of TE's undo history (1,795,761 checks); the journal's rule against speedlock 5's (512 cases; speedlock 5's breaks the rule in 15); and planted mistakes 2, 3, 4, 6, 9, 10 and 13, each caught. Mistake 12 (a tape load not seen) is not caught by this model, which never loads a tape after a lock; the emulator covers loads. TABLE.bin is TE's resampler table read from your own unit's firmware; without it the resampler's checks use a stand-in.

## The key scripts

`qa/inputs/` holds the soak's three input scripts and the modes', extremes' and listening runs' scripts, in op1emu's form (one event a line: `TIME_MS down|up|press KEY`, `TIME_MS turn KNOB STEPS`, `TIME_MS shot NAME`). Key 4 is tape, 6 to 9 T1 to T4 (tape held + T1 to T4: tracks 5 to 8 with `8 tracks`), 33 REC, 34 PLAY, 35 STOP, 36 `<<`, 37 `>>`, 47 the loop's switch; knob 2 is the grey knob, 63 holds it down and 56 is its click. Shots of the unit's screen may be shared; the disk, the firmware and the unit's files may not.
