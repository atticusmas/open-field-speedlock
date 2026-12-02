# Building speedlock

speedlock is built the way any pack by anyone is built: with open-field's own tools, linker scripts and the base's card header, and nothing else of open-field. `open-field.json` names the commit of open-field they are taken from. speedlock's own profile of OS 1.7.3 (its one place, each with its checksum) is `speedlock/profile.json`. The build needs no firmware file and reads none.

## What you need

- A checkout of [open-field](https://github.com/LaP0573/open-field) that has the commit `open-field.json` names (`0a202aac2d72c55020e55896beda54d669dd63bd`, on open-field's `main`). It does not have to stand at that commit: the build takes the files out of the checkout's history with `git archive`.
- The toolchain in that checkout's folder `open-xy/`. open-field's [docs/build.md](https://github.com/LaP0573/open-field/blob/main/docs/build.md) says how to get it. Or name another folder with `--open-xy`.
- Python 3.10 or later. The build uses the standard library only.

## Build

From this repository's folder, with open-field cloned beside it:

```bash
python -I build.py --open-field ../open-field
```

It builds into `out/` (the folder must be new or empty; name another with `--out`), and prints:

```
the same  speedlock.pack        46035 bytes  d18faeb40e507584a85aa1d846d13e4ad35746f49f0e50a33142fb563090cde9
room: 45452 bytes of pack room (body 30652 + lists 14800)
```

`the same` means the file came out byte for byte as `built.json` keeps it, and as `speedlock.pack` at the top of this repository is. It answers 0 then, 1 when the file differs, and 2 when it could not build. The full log of each step is `out/build.log`.

What it does:

1. Makes `out/work`: open-field's `tools/`, `linker/` and `module/build_r6e_card.h` at the named commit, a link to the toolchain, and a copy of `speedlock/`.
2. Makes the table of places again from `speedlock/profile.json` (`tools/table_build.py`) and holds it to its file in `speedlock/`.
3. Makes the directory of pictures again from `speedlock/recipe.json` (`tools/pack_build.py pictures`) and holds it to its file.
4. Makes the card again from `speedlock/recipe.json` (`tools/pack_build.py card`) and holds it to its file.
5. Builds the pack (`tools/pack_build.py build3`) and checks it (`tools/pack_build.py check`). A name the pack wants that no pack offers would leave it out on a unit, so that stops the build.
6. Holds the result to `built.json` and to `speedlock.pack`.

## The sources

| File | What |
| --- | --- |
| `speedlock/speedlock.cpp` | The pack: the hold and the popup, the plan, the render, the journal, the switch, the follow of TE's undo, the start's recovery |
| `speedlock/speedlock_core.h` | The arithmetic, with no address of the firmware in it: tempos, positions, TE's rounding, the resampler, the follow's rules |
| `speedlock/profile.json` | The one place, with its checksum for OS 1.7.3+0 and what ours does there |
| `speedlock/recipe.json` | The recipe: its card (level 6), its folder, its working memory, its picture |
| `speedlock/speedlock-page.svg.make` | The popup's picture instructions |
| `speedlock/speedlock_table.s`, `speedlock_pictures.s`, `speedlock_card.s` | Made by open-field's tools from the profile and the recipe. Never edit them by hand |
| `speedlock/tests/` | Checks on a computer: `sh speedlock/tests/run_tests.sh` |
| `tools/speedlock_picture.py` | Makes `speedlock-page.svg.make` from a copy of your unit's pictures |

## The popup's picture

`speedlock/speedlock-page.svg.make` is the popup: instructions the unit follows to put the page together from its own `delete_popup.svg`, `undo_popup.svg` and `tapebrowser.svg`. Nothing of the unit's pictures is in it: only places in them, found by the parts' names. To make it again after a change to `tools/speedlock_picture.py`:

```bash
OPEN_FIELD=../open-field python3 -I tools/speedlock_picture.py <your copy of content/display>
```

Never put the unit's pictures, or the picture made from them, into this repository.

## Changing speedlock

1. Change the source in `speedlock/`.
2. Give the pack a higher `version` in `speedlock/recipe.json`.
3. Make the made files again, in a scratch folder outside this repository, and copy them back:

   ```bash
   mkdir -p /tmp/speedlock-made && cd /tmp/speedlock-made
   git -C <your open-field> archive 0a202aac2d72c55020e55896beda54d669dd63bd tools | tar -x
   cp -R <this repository>/speedlock speedlock
   python -I tools/table_build.py --profile speedlock/profile.json --all
   python -I tools/pack_build.py pictures --recipe speedlock/recipe.json --out speedlock/speedlock_pictures.s
   python -I tools/pack_build.py card --recipe speedlock/recipe.json --out speedlock/speedlock_card.s
   cp speedlock/speedlock_table.s speedlock/speedlock_pictures.s speedlock/speedlock_card.s <this repository>/speedlock/
   ```

4. Build and keep the result (this writes `built.json` and `speedlock.pack` anew):

   ```bash
   python -I build.py --open-field ../open-field --out out-new --update
   ```

Never edit `built.json` by hand.

A new place in the firmware takes its checksum from open-field's `tools/place_sum.py`, run on your own copy of OS 1.7.3+0's file. The firmware's bytes never go into the profile or anywhere in this repository.

A build on a computer is not a try on a unit. The README says what was tried where.
