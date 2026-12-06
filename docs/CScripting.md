# C scripting

C is Mipsync's main scripting language. Mips# still works (choose it in
**Preferences > Scripting > New script language**), and one project can mix
both: each component uses whichever language its file is written in.

The same `.c` file runs in editor Play, in PC game builds and on the PS1.

| | Editor Play / PC games | PS1 |
|---|---|---|
| Compiler | Clang from the bundled Zig (`toolchain/zig`), nothing to install | GCC from the bundled PSn00bSDK |
| How it runs | All scripts of the project become one shared library; saving a script reloads it during Play | Linked into the game executable |
| `float` | Hardware floating point | Software floating point (slower; fine for game logic) |

## A component

One component per file. The struct is named after the file and holds the
component's state; its fields appear in the Inspector. Functions named
`<Type>_<event>` are its events.

```c
#include <mipsync.h>

typedef struct {
    MP_HEADER("Motion")
    float speed MP_RANGE(0, 360) MP_TOOLTIP("Degrees per second");
    MpEntity target;          /* drag an object here */
    MpAudioClip ding;         /* drag a sound here */
    float _angle;             /* '_' = private, not in the Inspector */
} Spinner;

MP_DEFAULTS(Spinner) = { .speed = 90 };

void Spinner_start(Spinner* self) {
    mp_log("spinning %s", mp_name(mp_self()));
}

void Spinner_update(Spinner* self, float dt) {
    mp_rotate(mp_self(), mp_vec3(0, self->speed * dt, 0));
}

void Spinner_on_trigger_enter(Spinner* self, MpEntity other) {
    mp_log("hit %s", mp_name(other));
}
```

### Fields

| C type | Inspector |
|---|---|
| `float`, `double` | number |
| `int` (and other integers, enums) | whole number |
| `bool` | checkbox |
| `MpVec3` | X / Y / Z |
| `MpEntity` | object reference |
| `MpAudioClip` | audio clip |
| `MpPrefab` | prefab |

Other types (arrays, pointers, nested structs, `MpCoro`) are allowed but stay
runtime-only. Names are shown nicely (`move_speed` becomes "Move Speed").

Annotations go after the field name: `MP_RANGE(min, max)`, `MP_MIN(min)`,
`MP_TOOLTIP("...")`, `MP_HEADER("...")` (before the field), `MP_NAME("...")`,
`MP_SPACE(px)`, `MP_ORDER(n)`, `MP_READONLY`, `MP_HIDE`, `MP_SHOW` (show a
`_` field).

### Events

`_awake`, `_start`, `_update(self, float dt)`, `_late_update(self, float dt)`,
`_on_destroy`, `_on_collision_enter/exit(self, MpEntity other)`,
`_on_trigger_enter/exit(self, MpEntity other)`.
Any other `<Type>_<name>(Type* self)` is a method that UI buttons can call
(`Spinner_toggle` is the button event "Toggle"). Functions with other
parameters, and `static` functions, are ordinary helpers.

## The API

Everything is declared in `mipsync.h` (open it in your editor for the full
list). Highlights:

- Objects: `mp_self`, `mp_find`, `mp_name`, `mp_is_valid`, `mp_set_active`,
  `mp_destroy`, `MP_GET(entity, Type)` (another C component's struct).
- Transform: `mp_position`, `mp_world_position`, `mp_rotation`,
  `mp_set_position`, `mp_set_rotation`, `mp_translate`, `mp_rotate`.
- Input: `mp_axis("LeftStickX")`, `mp_button("Cross")`, `mp_button_down`,
  `mp_key`, `mp_mouse_delta_x`, `mp_set_cursor_locked`.
- Physics: `mp_use_character_controller`, `mp_move`, `mp_is_grounded`,
  `mp_raycast`.
- Animator, audio (`mp_audio_play`, `mp_audio_play_clip`), camera
  (`mp_camera_rotate_pitch`, `mp_camera_follow`), scenes (`mp_load_scene`),
  prefabs and pools (`mp_spawn`, `mp_pool_acquire`), saves (`mp_save_*`) and
  UI (`mp_ui_set_text`, ...).
- Math: `mp_sqrt`, `mp_sin`, `mp_cos`, `mp_atan2`, `mp_lerp`, `mp_clamp`,
  `MpVec3` helpers (`mp_vec3`, `mp_add`, `mp_scale`, `mp_dot`, `mp_normalize`,
  ...). On the PS1 these avoid libm.
- Text: `mp_log`, `mp_warn`, `mp_error` and `mp_format` (printf-style, `%f`
  works on the PS1 too).
- Time: `mp_delta_time`, `mp_time`.

### Coroutines

```c
typedef struct { MpCoro _blink; } Lamp;

void Lamp_update(Lamp* self, float dt) {
    MP_CORO_BEGIN(&self->_blink, dt);
    for (;;) {
        mp_set_active(mp_self(), true);
        MP_WAIT_SECONDS(0.5f);
        mp_set_active(mp_self(), false);
        MP_WAIT_SECONDS(0.5f);
    }
    MP_CORO_END();
}
```

Locals do not survive a wait; keep state in the struct.

### Memory

The component struct is the main storage, so most scripts need no
allocation. `mp_scene_alloc(bytes)` returns zeroed memory that is freed when
the scene ends (on the PS1 it comes from a small fixed arena, 8 KB by
default). `malloc` is available on the PC but should be avoided in scripts
meant for the PS1.

## Shared code

`.c` and `.h` files under `assets/scripts/lib/` are not components: they are
compiled into every build (PC and PS1) and can be included by scripts, so
ordinary C libraries (for example single-header libraries) work as they are.

## Tools

- **Completion and errors in your editor:** the editor writes
  `.nostalty/scripts/desktop/compile_commands.json` and a `.clangd` file in
  the project, so any clangd-based editor (VS Code with the clangd
  extension, CLion, Neovim, ...) finds `mipsync.h`.
- **Debugging:** VS Code gets a "Mipsync: Debug C scripts (attach to
  editor)" launch configuration (CodeLLDB). Attach, set breakpoints, press
  Play.
- **Errors:** compiler messages appear in the Console with `file:line`.
  "Validate" on a script asset checks it without playing.
- **Crashes:** a bad pointer in a script stops Play and reports the event
  that crashed; the editor keeps running.

## Samples

`resources/scripting/samples/FirstPersonController.c` (next to the editor) is
the C version of the built-in first-person controller.
