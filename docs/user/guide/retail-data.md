# Running on the installed game's data

OpenLoader runs the game image you map against the CASC data of the D2R install it starts in, the
same way other loaders for D2R do: nothing is extracted or copied. The image's code and the
install's data can come from different builds, for example an older image against the current retail
install. That works as long as the newer data uses the formats the image's code can read.

## What must hold

1. **`.build.info` and `Data/` describe one build.** CASC opens the build configuration that the active
   row of `.build.info` names. A `.build.info` copied from another install names a configuration that
   `Data/config` does not have, and the game fails while loading its string and data tables. Always use
   the install's own `.build.info`.
2. **The data build is one the image can read.** Data from a different build is fine when no table
   layout or file format changed. `tools/datacompat` checks that (below), against a schema fingerprint
   of data the image is known to read, so no older install has to be kept.

## The launcher check

`ol_mapper_launch` checks the install before it reads the image when you pass `--game-dir`:

```
ol_mapper_launch --image <image> --game-dir "<D2R install>" [--data-policy <file>] [--strict-data-build] ...
```

| Check | Refusal |
|---|---|
| `.build.info` is present and has an active row with a version and a 32-digit build key | exit 14 |
| `Data/data`, `Data/indices` and `Data/config` exist | exit 14 |
| `Data/config` holds the build configuration `.build.info` names, and its `build-name` matches the version's build number | exit 15 |
| The data policy does not mark the data build incompatible with the image (and, with `--strict-data-build` or `untested = "refuse"`, lists it at all) | exit 16 |

Every run logs one line, for example
`OL-GAME-DATA status=ok version=1.2.1100 data_build=1100 config_build=1100 pairing=compatible image_build=1000`.
`pairing` is `native` (same build), `compatible` or `incompatible` (listed in the policy), `untested`
(not listed: a warning, or exit 16 with `--strict-data-build` or `untested = "refuse"`) or `not-checked`
(no policy).

When the check passes, the launcher makes `--game-dir` the working directory and sets
`OPENLOADER_GAME_DIR`, so the game and the compat core both resolve `.build.info`, `Data/` and `mods/`
from the install root.

## The data policy

The policy is the owner's own TOML file. It never ships in this repository, because it names real
builds.

```toml
schema = 1
image_build = 1000          # the build the image's code was made from
untested = "refuse"         # optional: refuse a data build not listed below ("warn", the default, only warns)

[[data]]
build = 1100                # a data build
status = "compatible"       # or "incompatible"
note = "how it was checked"
```

Unknown keys, a missing `image_build`, a bad `status` or `untested` value, or a build listed twice make
the launcher refuse with exit 16.

## Running new retail builds automatically

Record the format of data the image is known to read once, then check each new build against that record
before it is first launched:

```
python3 tools/datacompat/datacompat.py fingerprint --casclib <CascLib shared library> "<install>" -o schema.toml
python3 tools/datacompat/datacompat.py verify --casclib <CascLib shared library> "<install>" \
    --schema schema.toml --policy-entry
```

The fingerprint holds:

- for every Excel table, its `.txt` column names and its `.bin` record size, or why no record size can be
  derived (`short`, `empty`, `irregular`);
- for sprite, particles, Granny and texture files, the set of format-stamp header values the family uses;
- for cloth and the LOD descriptor, whose headers are offset tables, the header of each file;
- for every JSON file (`.json`, `.timelines`), a digest of its key schema;
- for every other file, its first four bytes.

The data build stamp and the `.txt` string tables are left out: `compare` grades their changes as content
only. The schema is derived from game data, so keep it next to the policy, never in this repository.

`verify` grades the new data the way `compare` does, and anything the schema does not cover needs review:

| Result | Exit | Policy entry |
|---|---|---|
| Same columns (any order), record sizes, known headers, JSON key schemas and leading bytes; files only added to families the schema has | 0, `compatible` | `status = "compatible"` |
| A `.bin` record size changed, or a header value the schema does not have | 1, `incompatible` | `status = "incompatible"` |
| Columns added or removed; a file removed; a record size that cannot be derived in either build (only a formula-code `*code.bin` table may keep the same reason); a changed JSON key schema or leading bytes; files of a family or extension the schema has none of | 3, `review` | none: a person decides |

Fingerprint a full install through `--casclib`. An extracted tree that holds only part of the data
gives a schema that sends every family it lacks to review; `fingerprint` names the header families it
found no files of.

`verify` reads an install the way the game does, through CASC. Loose files under `Data/` outside the CASC
storage folders are listed in a note and not read: the game uses them only when started with `-direct`.
A directory with a `.build.info` is refused without `--casclib`, so loose files are never fingerprinted by
mistake.

The launch flow for an image that should follow retail patches:

1. `datacompat buildinfo "<install>"` gives the data build. If the policy already lists it (or it is the
   image's build), go to step 3.
2. Run `verify --policy-entry`. On exit 0 or 1, append the printed `[[data]]` entry to the policy. On exit
   3, append nothing.
3. Launch with `--game-dir "<install>" --data-policy <policy> --strict-data-build` (or set
   `untested = "refuse"` in the policy). A compatible build runs; an incompatible one, and one left for
   review, exit 16 before the image is read.

## Comparing two builds with `tools/datacompat`

With both installs at hand, compare the data of the build the image was made for with the new one:

```
python3 tools/datacompat/datacompat.py compare --casclib <CascLib shared library> \
    --old "<install of the image's build>" --new "<current install>" --policy-entry
```

With `--casclib`, both installs are read in place through a CascLib build you supply; nothing is
written to them. Without it, `--old` and `--new` are directories of extracted files at their CASC paths.
Only files whose content differs are examined, by format:

| Family | What is compared |
|---|---|
| Excel `.txt` | column names (reordering is fine; added or removed columns need review) |
| Excel `.bin` | record size from the row count (a change is a format break) |
| JSON layouts, descriptors, timelines | key schema |
| String tables | key schema; entry counts are reported |
| Sprites, particles, Granny models and animations, textures, cloth, LOD descriptor | magic and format-version header fields |
| Anything else | the first four bytes |

The verdict is `compatible` (exit 0), `review` (exit 3: a person must look) or `incompatible` (exit 1).
`--policy-entry` prints a `[[data]]` entry for the policy when the verdict is not `review`.
`python3 tools/datacompat/datacompat.py buildinfo <install>` prints an install's active build.
