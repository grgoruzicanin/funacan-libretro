# Libretro Docs submission

The page in this repository follows the upstream core template
(`docs/meta/core-template.md`) and is written for the
[`libretro/docs`](https://github.com/libretro/docs) tree:

```
docs/library/funacan.md
```

A core is not submitted by copying that page alone. The upstream repository
keeps the page, its navigation entry, the core list, the license table and the
BIOS index in separate files. Submitting them in one pull request keeps the
new links and tables consistent and is the recommended practice; the upstream
README lists the same files as the updates for a new core. Paths below are
relative to the root of a `libretro/docs` checkout.

## Upstream files

| Upstream file | Required change |
|---|---|
| `docs/library/funacan.md` | Add Funacan's documentation |
| `mkdocs.yml` | Add the navigation entry |
| `docs/guides/core-list.md` | Add the core listing |
| `docs/development/licenses.md` | Add license information |
| `docs/library/bios.md` | Add the required BIOS files |
| `docs/meta/see-also.md` | Update if applicable |

The upstream checklist also names `docs/guides/softpatching.md` and
`docs/guides/retroachievements.md`; the core supports neither feature, so
those files do not change.

## `docs/library/funacan.md`

Copy the page from this repository, including the front-matter `title` and
`description` used by the rendered header and the search index. The firmware
paths, checksums, geometry, sample rate and option names must match
`funacan_libretro.info` and the source; the values in this repository are
generated from the actual implementation.

Keep the `## BIOS` heading. `docs/library/bios.md` links to
`funacan.md#bios`, so renaming that section breaks the BIOS index.

The page already uses the standard controller images (`../image/retropad/`),
links to `../development/licenses.md` and to the `Funtech - Super Acan`
libretro-database entry; all of those targets exist upstream. The local
copies of the controller images do not need to be submitted. The
compatibility section links to the public compatibility report at

```
https://github.com/grgoruzicanin/funacan-libretro/blob/main/docs/compatibility.md
```

Keep that link absolute. A repository-relative `../compatibility.md` works
here but has no upstream counterpart: `libretro/docs` has no
`docs/compatibility.md` and no Funtech page under
`docs/library/compatibility/`.

## `mkdocs.yml`

Add a `Funtech Emulation` group to `nav:`, under `Core Library: Emulation`,
between `Fujitsu Emulation` and `Galaksija Emulation`:

```yaml
      - 'Fujitsu Emulation':
        - 'Fujitsu - FM Towns (Geartowns)': 'library/geartowns.md'
      - 'Funtech Emulation':
        - 'Funtech - Super A''Can (Funacan)': 'library/funacan.md'
      - 'Galaksija Emulation':
        - 'Elektronika Inženjering - Galaksija (Galaksija)': 'library/galaksija.md'
```

The label must match the page `title`. The apostrophe in `A'Can` is doubled
because the label is a single-quoted YAML scalar.

## `docs/guides/core-list.md`

Add one row to the alphabetical `Core` table, between `FS-UAE` and `Fuse`:

```markdown
| [Funacan](../library/funacan.md) | Funtech Super A'Can | Emulates the Funtech Super A'Can through its original BIOS, with UM6618 video and UM6619 audio |
```

`System/Machine` holds the console name; the notes column is one sentence on
the core. Keep the link relative (`../library/funacan.md`), as newer rows do.

## `docs/development/licenses.md`

Add a row to the `## Cores` table, between `Frodo` and `Fuse`:

```markdown
| [Funacan](../library/funacan.md) | [GPLv3](https://github.com/grgoruzicanin/funacan-libretro/blob/main/LICENSE) | |
```

The linked `LICENSE` contains the GPL version 3 text and does not by itself
grant an "or later" option. The grant is stated in `NOTICE.md` and
`README.md` ("version 3 or (at your option) any later version"), with the
matching SPDX identifier `GPL-3.0-or-later`. That is the license the
documentation page and `funacan_libretro.info` (`license = "GPLv3"`)
advertise.

## `docs/library/bios.md`

Add one row to the BIOS index, between `FM Towns` and `GameBoy/GameBoy Color`:

```
Funtech Super A'Can           | Funacan            | [BIOS information](funacan.md#bios)
```

This file is only an index and does not repeat filenames or checksums. The
four required files are documented once in `docs/library/funacan.md` under
`## BIOS`, and must stay identical to the `firmware0`-`firmware3` entries in
`funacan_libretro.info`:

- `funacan/internal_68k.bin`
- `funacan/internal_6502_1.bin`
- `funacan/internal_6502_2.bin`
- `funacan/umc6650.bin`

All four are required (`firmware*_opt = "false"`); sizes and md5sums live in
the page's BIOS table. Keep recommending the `funacan/` subdirectory: it is
the path the info file declares, even though the core accepts a flat
`<system>/` fallback.

## `docs/meta/see-also.md`

The file only lists cores that are related in some way. Funacan is the only
Super A'Can core, so no entry is needed unless another core for the console is
added. Upstream does carry single-core sections (`## Apple`, `## FM Towns`), so
an entry is acceptable if the maintainers prefer one; place a `## Funtech`
section after `## FM Towns`:

```markdown
## Funtech

- [Funtech - Super A'Can (Funacan)](../library/funacan.md)
```

When a second A'Can core appears, list both under the same section.

## Validation

Build the site from the `libretro/docs` checkout (its README lists the
dependencies):

```sh
pip install -r docs/requirements.txt
mkdocs build --strict
mkdocs serve
```

`--strict` turns warnings into errors, so a missing page, a `nav` entry
pointing at the wrong path or a link to a nonexistent document fails the
build. Anchors are validated in MkDocs 1.6 and newer, but missing anchors are
informational by default (`validation.links.anchors: info`), so they do not
fail the build and need checking by hand. Upstream may already emit unrelated
warnings; check a clean checkout separately before attributing them to this
change.

Confirm these targets, including the anchor:

- `funacan.md#bios` from `docs/library/bios.md`
- `../library/funacan.md` from `docs/guides/core-list.md` and
  `docs/development/licenses.md`
- `../image/retropad/` from the page
- the compatibility link uses
  `https://github.com/grgoruzicanin/funacan-libretro/blob/main/docs/compatibility.md`,
  not `../compatibility.md`

## Pull request

1. Add the page, the four index edits above and, when a related core exists,
   the `docs/meta/see-also.md` entry, on one branch of `libretro/docs`.
2. Open one pull request that names the core, the upstream repository URL
   (`https://github.com/grgoruzicanin/funacan-libretro`) and the corresponding
   `libretro-super` info-file PR. Buildbot onboarding is separate: it needs a
   Libretro-operated GitLab CI mirror of the repository.
3. Include screenshots only if their rights are clear; game screenshots are
   copyrighted and are not shipped in this repository.

Documentation must be updated whenever a core option, BIOS name, checksum,
geometry, controller mapping or license changes. The page and the upstream
copy are separate files, so update both, and keep the BIOS table in step with
`funacan_libretro.info`.
