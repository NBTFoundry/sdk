---
name: port-package
description: Describe, sign and verify an NBT application package, including app-owned icons and display names. Use when packaging a port or changing its artwork, package arguments, capabilities or assets.
---
<!-- SPDX-License-Identifier: MPL-2.0 -->
# The package

`release/package.args` holds one `tools/package.py` argument per line (`#`
comments allowed). `make package` and the release workflow both pass it and
add the version, sequence, key, output and executable. Contract:
`manager/docs/app-bridge.md`.

```
--app
<id>
--compat
nbt_6.5_armv7
--bridge
1.5
--bridge-uses
show,controller
--bridge-optional
status,live-settings,gamepad
--setting
<key>|<Label>|<default>|<choice>,<choice>
--icon
release/icon.png
--name
My app
```

- `--app`: the lowercase id from port-survey; never changes.
- Artwork lives in the app repository: `release/icon.png`, its editable
  source when available, and `release/ICON-LICENSE.md`. `--icon` takes a
  non-interlaced 256 x 256, 8-bit RGBA PNG of at most 128 KiB; `--name`
  takes 1-64 printable ASCII characters without outer spaces. Paths are
  relative to the repository root. The packager adds signed
  `nbt/icon.png` and `nbt/name.txt` assets automatically; keep those reserved
  paths out of other asset folders. The app's artwork follows updates and
  rollback; missing artwork uses the letter fallback. Export and community
  submission details: [app icon guide](https://github.com/NBTFoundry/community-apps/blob/main/docs/app-icons.md).
- `--bridge`: the bridge version, 1.5 or newer (1.6 for `hold`, `car-data`,
  `net`; 1.7 for `runner`). The manager does not start an application
  declaring an older one than 1.5.
- A module or guest (port-module) declares `--bridge 1.7` and `runner` in
  `--bridge-uses`, never optional: the manager's runner starts it. The
  packer refuses `runner` without the payload's NBT ABI note, and the note
  without `runner`.
- Capabilities (bridge 1.5): `show`, `status`, `live-settings`, `controller`,
  `gamepad`, `files`, `most`. `--bridge-uses`: those it cannot run without
  (`show` only if it draws on the manager's surface); `--bridge-optional`:
  those it uses when present. An empty value is written `--bridge-uses=` (the
  packer skips blank lines).
- `files` needs `--bridge-files ext,ext|<largest file MiB>|<quota MiB>`;
  `most` needs `--bridge-most` (`manager/docs/most-bridge.md`).
- Settings: at most 12; key `[a-z][a-z0-9_]{0,15}`; label up to 24
  characters; 1 to 6 choices of `[a-z0-9_-]{1,12}`; the default is one of
  them. The whole manifest stays under 2,048 bytes. The app reads them with
  `lifecycle.settings()` and treats an unknown value as the default.
- Information the phone app shows before an install: up to 8
  `--property '<label>|<value>'` (label up to 24, value up to 64 printable
  ASCII characters) and up to 20 `--text '<line>'` (up to 120; `--text=` for
  an empty line between paragraphs). Use it for upstream's version and
  required notices: when the version comes from the pin, generate that line
  and check it in `make test` (nf-android-auto's `tools/package_args.py`).
  A manager older than this format refuses such a package.
  For generated package arguments, add artwork to their source file and
  regenerate; retain the generator's stale-file check.
- Files besides the executable (data, levels, sounds, a helper program):
  `--assets <folder>` on the `package.py` command line, not in
  `package.args` (CI passes the folder itself). They install in
  `NBT_ASSETS_DIR` (`lifecycle.assets_dir()`), read only, and follow the
  executable through updates and rollbacks. Paths: up to 8 names of
  `A-Z a-z 0-9 . _ + -`, none starting with a dot; up to 4,096 files,
  256 MiB unpacked, 64 MiB packed with the executable. Needs NBT Manager
  0.20.1 (`manager/PROTOCOL.md`, "Assets").
- Version and sequence: tag `vX.Y.Z` gives sequence `X*1000000+Y*1000+Z`.
  The app's own numbers, not upstream's; which part to raise: the manager's
  `release-version` skill. Test packages before the first
  release: `0.0.N` with sequence `N`. The car refuses a sequence that does
  not rise.
- Health check: after install and update the manager starts the app with
  `NBT_LAUNCH=check`; it must report ready and exit 0 without screen or input.

Check:

```sh
make package APP_KEY=<test key> APP_VERSION=0.0.1 APP_SEQ=1
make -C ../manager host        # builds nbt-verify, if missing
../manager/build/nbt-verify build/<id>-0.0.1.nbt ../manager/release/apps-public.pem <id> nbt_6.5_armv7
```

The test key is the workspace's (`CLAUDE.md`); `nbt-verify` against
`apps-public.pem` passes only for packages signed with it.
Package the real release payload with its intended version and sequence before
tagging: artwork adds asset metadata to the same 2,048-byte manifest. If it
overflows, shorten descriptive text while retaining required notices and every
capability declaration. The shared packager validates the PNG's pixels and CRCs.
