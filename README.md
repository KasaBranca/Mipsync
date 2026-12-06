<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/mipsync-logo-dark.svg">
    <img src="docs/images/mipsync-logo-light.svg" alt="Mipsync Engine" width="640">
  </picture>
</p>

<p align="center">
  <strong>A modern game editor for building games that run on the original PlayStation.</strong>
</p>

<p align="center">
  <a href="#license"><img alt="license GPL-2.0-or-later (editor), MIT (runtime)" src="https://img.shields.io/badge/license-GPL--2.0--or--later%20%2F%20MIT%20runtime-3da639?style=flat-square"></a>
  <img alt="C++ 20" src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square">
  <img alt="platform Windows and macOS" src="https://img.shields.io/badge/platform-Windows%20%7C%20macOS-0078D4?style=flat-square">
  <img alt="target PlayStation" src="https://img.shields.io/badge/target-PlayStation-6f2da8?style=flat-square">
  <img alt="active development" src="https://img.shields.io/badge/development-active-f5c542?style=flat-square">
  <a href="https://mipsyncweb.pages.dev/"><img alt="website live" src="https://img.shields.io/badge/website-live-2cb67d?style=flat-square"></a>
</p>

<p align="center">
  <a href="https://github.com/sponsors/KasaBranca">
    <img alt="Sponsor KasaBranca" src="https://img.shields.io/badge/Sponsor-KasaBranca-ea4aaa?style=for-the-badge&amp;logo=githubsponsors&amp;logoColor=white">
  </a>
  <a href="https://discord.com/invite/snHHxK2B7G">
    <img alt="Join the Mipsync Discord" src="https://img.shields.io/badge/Join-Discord-5865F2?style=for-the-badge&amp;logo=discord&amp;logoColor=white">
  </a>
</p>

<p align="center">
  <a href="https://mipsyncweb.pages.dev/">Website</a> ·
  <a href="#build-for-playstation">PS1 target</a> ·
  <a href="#mips-scripting">Mips#</a> ·
  <a href="#live-command-platform">Command-line tools</a> ·
  <a href="https://discord.com/invite/snHHxK2B7G">Discord</a>
</p>

Mipsync brings a familiar scene-editor workflow to PlayStation homebrew. Build levels visually, write gameplay in Mips#, preview instantly on Windows, and export the same project to a real PS1 runtime.

No hand-authored render packets. No separate scene conversion utility. No need to rebuild your game around a disconnected retro toolchain.

> [!TIP]
> If the idea of making real PlayStation games with a modern editor resonates with you, consider starring the repository. It helps more homebrew developers discover Mipsync.

## See Mipsync in action

<table>
  <tr>
    <td width="50%" align="center">
      <img src="docs/images/editor-scene-view.png" alt="Mipsync Scene View and editor workspace"><br>
      <sub><strong>Visual scene authoring</strong> — Hierarchy, Scene View, Inspector, scripts, and assets in one workspace.</sub>
    </td>
    <td width="50%" align="center">
      <img src="docs/images/editor-game-view.png" alt="Mipsync Game View and UI authoring"><br>
      <sub><strong>Game and UI preview</strong> — Build menus, HUDs, cameras, and playable scenes without leaving the editor.</sub>
    </td>
  </tr>
  <tr>
    <td width="50%" align="center">
      <img src="docs/images/ps1-runtime.png" alt="A Mipsync project running in a PlayStation emulator"><br>
      <sub><strong>Actual PS1 output</strong> — The authored project running through the PlayStation runtime.</sub>
    </td>
    <td width="50%" align="center">
      <img src="docs/images/animator-controller.png" alt="Mipsync Animator Controller graph"><br>
      <sub><strong>Animator Controller</strong> — Create states, parameters, and visual transitions for character animation.</sub>
    </td>
  </tr>
</table>

## Why Mipsync?

- **A complete visual editor** — Scene and Game views, Hierarchy, Inspector, Project browser, component workflows, undo, layouts, and play mode.
- **Real PlayStation output** — Export meshes, textures, animation, scripts, scenes, audio, UI, physics, and runtime data to a PS1 build.
- **Mips# gameplay scripting** — A focused, component-based language inspired by the practical Unity C# workflow and designed to behave consistently in editor play mode and PS1 builds.
- **Built-in world building** — Create and edit ProModeler geometry, materials, colliders, pivots, subdivisions, and rendering presets directly in the scene.
- **Animation without guesswork** — Animator graphs, parameters, transitions, exit times, imported skeletal animation, and PS1-oriented animation export.
- **PS1-aware rendering** — Affine texture mapping, fog, culling, geometry budgets, UV handling, and other constraints are handled by a runtime built for the target.
- **One-click iteration** — Build and launch through the integrated emulator workflow; packaged builds use PCSX-Redux and OpenBIOS, so a retail BIOS is not required for normal testing.
- **Agent-friendly automation** — A typed command platform and `mipsync` CLI can inspect and edit the live project while changes remain visible in the editor.
- **A project Hub** — Create, organize, and launch projects and editor versions from the React + Tauri Mipsync Hub.

## From idea to PlayStation

```text
Scene + assets + Mips#
          │
          ▼
   Mipsync Editor
   ├─ Windows preview
   ├─ Live CLI control
   └─ PS1 export pipeline
          │
          ▼
  PS-X EXE + CUE image
          │
          ├─ Emulator
          └─ Compatible hardware workflow
```

The Windows editor gives you rapid iteration and modern tooling. The exporter turns the project into generated scene data, optimized assets, Mips# bytecode, and the bundled C runtime used by the PlayStation build.

## Get started

Visit the [Mipsync website](https://mipsyncweb.pages.dev/) for the current project and download information, or build the editor directly from source.

### Requirements

- Windows 10 or Windows 11, or macOS
- Git
- CMake 3.25 or newer
- A C++20 MinGW-w64 toolchain on `PATH` (Windows), or the Xcode Command Line Tools and Ninja (macOS)
- Node.js 20+ and Rust when building the Hub
- [PSn00bSDK](https://github.com/Lameguy64/PSn00bSDK) for compiling PS1 targets

### Build the editor

```powershell
git clone https://github.com/KasaBranca/Mipsync.git
cd Mipsync
.\scripts\BuildEngine.ps1
```

The editor executable is generated at `build/src/MipsyncEngine.exe`.

The script uses the bundled `tools/ninja.exe` and a short source junction so
paths containing spaces or Japanese characters work with MinGW. It runs
configure, build, and tests. It finds GCC/G++ on `PATH` or in the standard
MSYS2 `mingw64` / `ucrt64` directories. For another installation, pass
`-CompilerRoot C:\Tools\mingw64\bin`. Use `-Step Configure`, `-Step Build`, or
`-Step Test` to run one stage, and `-Jobs 4` to change the default parallelism of 2.

Open a project explicitly with:

```powershell
.\build\src\MipsyncEngine.exe --project "C:\path\to\project"
```

On macOS, build and open a project with:

```sh
cmake --preset default && cmake --build --preset default
./build/src/MipsyncEngine --project /path/to/project
```

Apple Silicon builds bundle the native PCSX-Redux app and OpenBIOS. CMake
downloads the pinned upstream build alongside the editor. For an offline
editor-only build, configure with `-DMIPSYNC_BUNDLE_PS1_RUNTIME=OFF`. On Intel
Macs, choose an installed emulator in Build Settings. Set `PSN00BSDK` to a
PSn00bSDK built for macOS to compile PS1 games.

A Mipsync project directory contains a `nostalty.project` file.

### Build the Hub

```powershell
cd hub-tauri
npm ci
npm run build
npm run tauri build
```

Use `npm run tauri dev` for Hub development. Set `MIPSYNC_ENGINE` when the locally built editor is not beside the Hub executable.

## Build for PlayStation

Set `PSN00BSDK` to your PSn00bSDK installation, then build from the editor or command line:

```powershell
$env:PSN00BSDK = "C:\path\to\PSn00bSDK"
.\build\src\MipsyncEngine.exe --build-disc "C:\path\to\project"
```

Successful builds produce a PS-X executable and disc image under:

```text
Builds/PS1/<Product>/out/
├─ PSX.EXE
├─ game.cue
└─ SYSTEM.CNF
```

The packaged editor includes an emulator-oriented testing workflow using PCSX-Redux and OpenBIOS. Sony BIOS images and proprietary Sony SDK material are not distributed by this project.

### Native PS1 script export

PS1 scripts are now lowered to C and compiled to native MIPS with PSn00bSDK.
Editor Play and Windows players keep the VM. The native target also implements
Save on memory cards, Raycast, BIOS Quit and runtime audio clip selection.
See [native export and platform API behavior](docs/NativePS1.md) for usage,
capacity limits and validation. Included in Mipsync 1.0.0f1.

## Scripting in C

Scripts are C components: the struct named after the file is the component's
state (its fields appear in the Inspector) and `<Type>_<event>` functions are
its events. The same file runs in editor Play and PC games (compiled by the
bundled Zig/Clang, reloaded on save) and on the PS1 (bundled PSn00bSDK GCC).

```c
#include <mipsync.h>

typedef struct {
    float speed MP_TOOLTIP("Degrees per second");
} Rotator;

MP_DEFAULTS(Rotator) = { .speed = 90.0f };

void Rotator_update(Rotator* self, float dt) {
    mp_rotate(mp_self(), mp_vec3(0.0f, self->speed * dt, 0.0f));
}
```

Completion and errors work in any clangd editor, and C libraries can be used
as they are. See [C scripting](docs/CScripting.md).

### Mips# (legacy)

Mips#, the earlier C#-like language, is still supported: choose it in
Preferences > Scripting, and mix both languages in one project. See
[object destruction](docs/ObjectDestruction.md) and
[object references](docs/ObjectReferences.md) for its API.

## Live command platform

Keep the editor open while using the CLI from a terminal—or an AI coding agent. Commands run through the editor's typed command registry, appear immediately in the UI, integrate with Undo, and support structured JSON output.

```powershell
mipsync search "create and place an object"
mipsync describe entity.create
mipsync entity create Crate --primitive cube --x 2 --y 1 --z -3
mipsync entity transform Crate --ry 45
mipsync material create assets/materials/Red.nmat 0.8 0.1 0.1
mipsync material apply Crate assets/materials/Red.nmat
mipsync runtime play
```

Use `mipsync help`, `mipsync search`, and `mipsync describe` to discover commands without memorizing the command surface.

Agents use the versioned [`mipsync-cli` Skill](skills/mipsync-cli/SKILL.md) for safe project routing, structured inspection, verified scene authoring, Mips# validation, and playtest workflows. Opening a project installs it into the standard `.agents/skills` discovery path and adds a managed `AGENTS.md` rule requiring it for Mipsync project operations.

## Repository map

| Path | What lives here |
|---|---|
| `src/` | C++20 engine, editor, renderer, physics, asset pipeline, Mips# compiler and VM |
| `templates/ps1/` | PS1 runtime and generated-build templates |
| `hub-tauri/` | React + Tauri project Hub |
| `skills/` | Reusable Agent Skills for operating Mipsync tooling |
| `tests/` | Runtime, command-platform, modeling, physics, and scripting regressions |

Generated binaries, proprietary platform material, and private test projects are intentionally kept outside the public source tree; release automation and manifests are maintained here for reproducible publishing.

## Contributing

Issues, experiments, documentation improvements, engine work, and Mips# contributions are welcome. AI-assisted contributions are welcome too; contributors remain responsible for understanding, reviewing, testing, and licensing everything they submit.

Pull requests are built and tested on Windows and macOS by CI. Before opening one:

```powershell
cmake --build --preset default
ctest --test-dir build -C Release --output-on-failure
```

## Project status

Mipsync 1.0.0f1 starts the `MAJOR.MINOR.PATCH[abf]BUILD` release series. Calendar-era
Hub users need a one-time manual Hub update; projects and existing editor
installations are retained. See [versioning and upgrade instructions](docs/Versioning.md).

Project-local renderer sources are created automatically when opening new or existing games. Edit `renderer/pc/` for PC/Editor GLSL and `renderer/ps1/runtime/` for the PS1 C renderer. Customized files survive engine upgrades; the project CLI Skill is synchronized to the running Editor. See [Project renderers](docs/ProjectRenderers.md).

Mipsync is under active development. Project formats, editor workflows, Mips# behavior, and PS1 output can evolve between revisions. Keep backups and validate exported builds on your intended emulator or hardware.

## License

The Mipsync editor is distributed under the GNU General Public License, version 2 or later ([`LICENSE`](LICENSE)): it bundles and drives a fork of PCSX-Redux in its Emulator panel. The PS1 runtime, the PC game player, templates and all other original sources without a GPL header remain available under the MIT License ([`LICENSE-MIT`](LICENSE-MIT)), so games made with Mipsync can use any license. See [`LICENSING.md`](LICENSING.md) for details. Third-party components remain governed by their respective licenses and retained notices.

<p align="center">
  <strong>Make something wonderfully strange for a console from 1994.</strong><br>
  <sub>Built with stubborn optimism, fixed-point math, and a love for low-poly worlds.</sub>
</p>
