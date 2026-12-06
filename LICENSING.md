# Licensing

Mipsync is distributed under two licenses, chosen so that the editor can
bundle GPL software while the games made with it stay yours to license.

## The editor: GPL-2.0-or-later

The Mipsync editor (the `MipsyncEngine` executable and the installation it
ships in) is distributed under the **GNU General Public License, version 2 or
(at your option) any later version**. See [`LICENSE`](LICENSE).

The editor runs a fork of PCSX-Redux (GPL-2.0-or-later) in its Emulator
panel. The sources that integrate it carry
`SPDX-License-Identifier: GPL-2.0-or-later` and are licensed under the GPL
only:

- `src/editor/EditorEmulatorPanel.cpp`
- `src/editor/EmulatorBridge.h`, `src/editor/EmulatorBridge.cpp`

The emulator fork itself lives in its own repository (`pcsx-redux-mipsync`,
branch `mipsync`) under GPL-2.0-or-later. Its corresponding source must be
offered with every editor distribution that bundles it.

## Everything a game ships: MIT

All other original Mipsync source code is also available under the
**MIT License** ([`LICENSE-MIT`](LICENSE-MIT)). In particular, these are MIT
and never require a game to adopt the GPL:

- the PS1 runtime (`templates/ps1/starter/runtime/`, copied into projects as
  `renderer/ps1/runtime/`), compiled into every PS1 game;
- the C scripting API (`resources/scripting/include/`: `mipsync.h` and the
  headers the editor's generated glue uses) and the PS1 side of it
  (`runtime/mipsync_c.c`), compiled into every game with C scripts;
- the PC game player (`MipsyncPlayer`), built from the MIT-licensed sources
  only; PC builds ship it instead of the editor executable;
- project templates, the PC renderer shaders (`renderer/pc/`) and built-in
  assets created by Mipsync.

A game built with Mipsync is the developer's own work and may be released
under any license, including a proprietary one, subject only to the notices
of the components it ships (see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md),
e.g. MPL-2.0 for PSn00bSDK's libraries and OFL-1.1 for the bundled fonts).

## Contributions

Contributions are accepted under the license of the file they change: MIT
for files without a GPL SPDX header (which then remain usable under both
licenses), GPL-2.0-or-later for files that carry one.
