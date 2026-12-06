/* SPDX-License-Identifier: MIT */
/*
 * mipsync.h - the Mipsync C scripting API (v1)
 *
 * One component per .c file. The struct named after the file is the
 * component's state; its non-hidden fields appear in the Inspector.
 * Functions named <Type>_<event> are its events:
 *
 *     #include <mipsync.h>
 *
 *     typedef struct {
 *         float speed MP_RANGE(0, 20);   // Inspector field with a slider
 *         MpEntity target;               // drag an object here
 *         int _jumps;                    // leading '_': runtime only
 *     } Player;
 *
 *     MP_DEFAULTS(Player) = { .speed = 5 };
 *
 *     void Player_update(Player* self, float dt) {
 *         MpVec3 move = mp_vec3(mp_axis("Horizontal"), 0, mp_axis("Vertical"));
 *         mp_translate(mp_self(), mp_scale(move, self->speed * dt));
 *     }
 *
 * Events (all optional; dt / other may be left out):
 *     _awake(T*)  _start(T*)  _update(T*, float dt)  _late_update(T*, float dt)
 *     _on_destroy(T*)  _on_spawn(T*)  _on_despawn(T*)
 *     _on_collision_enter(T*, MpEntity other)  _on_collision_exit(...)
 *     _on_trigger_enter(T*, MpEntity other)    _on_trigger_exit(...)
 * Any other non-static void T_name(T* self) can be called by a UI Button.
 *
 * The same code runs in the editor (compiled by the bundled Zig/Clang) and on
 * the PS1 (compiled by the bundled PSn00bSDK GCC). Numbers are float on both;
 * the PS1 computes them in software, which is fine for game logic.
 */
#ifndef MIPSYNC_H
#define MIPSYNC_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mipsync_host_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MIPSYNC_API_VERSION 1

/* ── Types ─────────────────────────────────────────────────────────────── */

typedef struct MpVec3 { float x, y, z; } MpVec3;

/* An object in the scene. Copy it freely; it never dangles: a destroyed
 * object simply stops being valid (mp_is_valid returns false). */
typedef struct MpEntity { uint32_t handle; } MpEntity;

/* Asset references set in the Inspector (project-relative paths). */
typedef struct MpAudioClip { const char* path; } MpAudioClip;
typedef struct MpPrefab { const char* path; } MpPrefab;

#define MP_NO_ENTITY ((MpEntity){ 0 })

/* ── Inspector annotations ─────────────────────────────────────────────────
 * Written after a field name, before the ';':
 *     float speed MP_RANGE(0, 20) MP_TOOLTIP("Metres per second");
 * The compiler ignores them; the editor reads them from the source. */
#define MP_RANGE(min, max)
#define MP_TOOLTIP(text)
#define MP_HEADER(text)
#define MP_MIN(min)             /* lowest value the Inspector accepts */
#define MP_NAME(text)           /* label shown instead of the field name */
#define MP_SPACE(pixels)        /* gap above the field */
#define MP_ORDER(n)             /* sort key; lower first (default 0) */
#define MP_READONLY             /* shown, but only the script changes it */
#define MP_HIDE                 /* runtime only, like a leading '_' */
#define MP_SHOW                 /* show a '_' field in the Inspector anyway */

/* Default Inspector values: MP_DEFAULTS(Player) = { .speed = 5 }; */
#if defined(__GNUC__) || defined(__clang__)
#define MP__UNUSED __attribute__((unused))
#else
#define MP__UNUSED
#endif
#define MP_DEFAULTS(Type) static const Type Type##__defaults MP__UNUSED

/* Another C script on an object: Health* hp = MP_GET(target, Health);
 * NULL when the object has no such script (or is gone). */
#define MP_GET(entity, Type) ((Type*)mp__script((entity), #Type))

/* ── Engine calls (implemented by the editor and by the PS1 runtime) ───── */

enum { MP_NIL = 0, MP_NUMBER, MP_BOOL, MP_STRING, MP_ENTITY, MP_VEC3, MP_AUDIO_SOURCE };
typedef struct MpValue {
    int32_t tag;
    float number;
    MpVec3 vec;
    const char* text;
    MpEntity entity;
} MpValue;

enum { MP__POSITION = 0, MP__ROTATION, MP__SCALE, MP__WORLD_POSITION };
enum { MP_LOG_INFO = 0, MP_LOG_WARNING, MP_LOG_ERROR };

#define MP_API_LIST(X) \
    X(MpValue, mp__call, (int id, int argc, const MpValue* argv), (id, argc, argv)) \
    X(MpEntity, mp_self, (void), ()) \
    X(float, mp_delta_time, (void), ()) \
    X(float, mp_time, (void), ()) \
    X(MpVec3, mp__get_vec3, (MpEntity e, int member), (e, member)) \
    X(void, mp__set_vec3, (MpEntity e, int member, MpVec3 v), (e, member, v)) \
    X(void*, mp__script, (MpEntity e, const char* type), (e, type)) \
    X(bool, mp_is_valid, (MpEntity e), (e)) \
    X(uint32_t, mp_entity_id, (MpEntity e), (e)) \
    X(void, mp__log, (int level, const char* text), (level, text)) \
    X(int, mp__vformat, (char* out, size_t size, const char* format, va_list args), (out, size, format, args)) \
    X(void*, mp_scene_alloc, (size_t bytes), (bytes)) \
    X(float, mp_sqrt, (float x), (x)) \
    X(float, mp_sin, (float radians), (radians)) \
    X(float, mp_cos, (float radians), (radians)) \
    X(float, mp_atan2, (float y, float x), (y, x))

#ifdef MIPSYNC_PS1
#define MP__DECLARE(ret, name, params, args) ret name params;
MP_API_LIST(MP__DECLARE)
#undef MP__DECLARE
#else
/* Desktop: the editor hands the script library a table of these functions. */
typedef struct MpHostApi {
    uint32_t version;
    uint32_t size;
#define MP__MEMBER(ret, name, params, args) ret (*name) params;
    MP_API_LIST(MP__MEMBER)
#undef MP__MEMBER
} MpHostApi;
extern const MpHostApi* mp__api;
#define MP__THUNK(ret, name, params, args) static inline ret name params { return mp__api->name args; }
MP_API_LIST(MP__THUNK)
#undef MP__THUNK
#endif

/* The engine includes this header for the types above only. */
#ifndef MIPSYNC_HOST_SIDE

/* ── Values passed to engine calls ─────────────────────────────────────── */

static inline MpValue mp__num(float n) { MpValue v = { .tag = MP_NUMBER }; v.number = n; return v; }
static inline MpValue mp__bool(bool b) { MpValue v = { .tag = MP_BOOL }; v.number = b ? 1.0f : 0.0f; return v; }
static inline MpValue mp__str(const char* s) { MpValue v = { .tag = MP_STRING }; v.text = s ? s : ""; return v; }
static inline MpValue mp__ent(MpEntity e) { MpValue v = { .tag = MP_ENTITY }; v.entity = e; return v; }
/* The AudioSource on an object. */
static inline MpValue mp__audio(MpEntity e) { MpValue v = { .tag = MP_AUDIO_SOURCE }; v.entity = e; return v; }
#define MP__CALL(id, ...) mp__call((id), (int)(sizeof((MpValue[]){ __VA_ARGS__ }) / sizeof(MpValue)), (MpValue[]){ __VA_ARGS__ })
#define MP__CALL0(id) mp__call((id), 0, NULL)
static inline float mp__f(MpValue v) { return v.tag == MP_NUMBER || v.tag == MP_BOOL ? v.number : 0.0f; }
static inline bool mp__b(MpValue v) { return mp__f(v) != 0.0f || v.tag == MP_ENTITY; }
static inline MpEntity mp__e(MpValue v) { return v.tag == MP_ENTITY ? v.entity : MP_NO_ENTITY; }

/* ── Math ──────────────────────────────────────────────────────────────── */

#define MP_PI 3.14159265358979f
#define MP_DEG2RAD (MP_PI / 180.0f)
#define MP_RAD2DEG (180.0f / MP_PI)

static inline float mp_abs(float x) { return x < 0 ? -x : x; }
static inline float mp_min(float a, float b) { return a < b ? a : b; }
static inline float mp_max(float a, float b) { return a > b ? a : b; }
static inline float mp_clamp(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float mp_clamp01(float x) { return mp_clamp(x, 0.0f, 1.0f); }
static inline float mp_sign(float x) { return x > 0 ? 1.0f : x < 0 ? -1.0f : 0.0f; }
static inline float mp_lerp(float a, float b, float t) { return a + (b - a) * mp_clamp01(t); }
static inline float mp_floor(float x) { float t = (float)(int32_t)x; return t > x ? t - 1.0f : t; }
static inline float mp_ceil(float x) { float t = (float)(int32_t)x; return t < x ? t + 1.0f : t; }
static inline float mp_round(float x) { return mp_floor(x + 0.5f); }
static inline float mp_move_towards(float from, float to, float max_step) {
    return mp_abs(to - from) <= max_step ? to : from + mp_sign(to - from) * max_step;
}

static inline MpVec3 mp_vec3(float x, float y, float z) { MpVec3 v = { x, y, z }; return v; }
#define MP_VEC3_ZERO    mp_vec3(0, 0, 0)
#define MP_VEC3_ONE     mp_vec3(1, 1, 1)
#define MP_VEC3_UP      mp_vec3(0, 1, 0)
#define MP_VEC3_RIGHT   mp_vec3(1, 0, 0)
#define MP_VEC3_FORWARD mp_vec3(0, 0, -1)
static inline MpVec3 mp_vec3_add(MpVec3 a, MpVec3 b) { return mp_vec3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline MpVec3 mp_vec3_sub(MpVec3 a, MpVec3 b) { return mp_vec3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline MpVec3 mp_vec3_mul(MpVec3 a, MpVec3 b) { return mp_vec3(a.x * b.x, a.y * b.y, a.z * b.z); }
static inline MpVec3 mp_scale(MpVec3 v, float s) { return mp_vec3(v.x * s, v.y * s, v.z * s); }
static inline MpVec3 mp_neg(MpVec3 v) { return mp_vec3(-v.x, -v.y, -v.z); }
static inline float mp_dot(MpVec3 a, MpVec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline MpVec3 mp_cross(MpVec3 a, MpVec3 b) {
    return mp_vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline float mp_length(MpVec3 v) { return mp_sqrt(mp_dot(v, v)); }
static inline float mp_distance(MpVec3 a, MpVec3 b) { return mp_length(mp_vec3_sub(a, b)); }
static inline MpVec3 mp_normalize(MpVec3 v) {
    float len = mp_length(v);
    return len > 1e-6f ? mp_scale(v, 1.0f / len) : MP_VEC3_ZERO;
}
static inline MpVec3 mp_vec3_lerp(MpVec3 a, MpVec3 b, float t) {
    t = mp_clamp01(t);
    return mp_vec3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
}
static inline float mp__fadd(float a, float b) { return a + b; }
static inline float mp__fsub(float a, float b) { return a - b; }
/* mp_add / mp_sub work on both MpVec3 and numbers. */
#define mp_add(a, b) _Generic((a), MpVec3: mp_vec3_add, default: mp__fadd)((a), (b))
#define mp_sub(a, b) _Generic((a), MpVec3: mp_vec3_sub, default: mp__fsub)((a), (b))

/* ── Logging ───────────────────────────────────────────────────────────── */

static inline void mp__logv(int level, const char* format, va_list args) {
    char text[256];
    mp__vformat(text, sizeof(text), format, args);
    mp__log(level, text);
}
/* printf-style; %f works on the PS1 too. Shown in the Console. */
static inline void mp_log(const char* format, ...) {
    va_list args; va_start(args, format); mp__logv(MP_LOG_INFO, format, args); va_end(args);
}
static inline void mp_warn(const char* format, ...) {
    va_list args; va_start(args, format); mp__logv(MP_LOG_WARNING, format, args); va_end(args);
}
static inline void mp_error(const char* format, ...) {
    va_list args; va_start(args, format); mp__logv(MP_LOG_ERROR, format, args); va_end(args);
}
/* snprintf with the same formatting as mp_log (for UI text and the like). */
static inline int mp_format(char* out, size_t size, const char* format, ...) {
    va_list args; va_start(args, format);
    int n = mp__vformat(out, size, format, args);
    va_end(args);
    return n;
}

/* ── Objects and transforms ────────────────────────────────────────────── */

static inline MpEntity mp_find(const char* name) { return mp__e(MP__CALL(MP_HF_SCENE_FIND, mp__str(name))); }
static inline MpEntity mp_entity_from_id(uint32_t id) { return mp__e(MP__CALL(MP_HF_ENTITY_FROMID, mp__num((float)id))); }
static inline bool mp_same(MpEntity a, MpEntity b) { return a.handle == b.handle; }
static inline const char* mp_name(MpEntity e) {
    MpValue v = MP__CALL(MP_HF_ENTITY_GETNAME, mp__ent(e));
    return v.tag == MP_STRING && v.text ? v.text : "";
}
static inline void mp_set_active(MpEntity e, bool active) { MP__CALL(MP_HF_ENTITY_SETACTIVE, mp__ent(e), mp__bool(active)); }
static inline bool mp_is_active(MpEntity e) { return mp__b(MP__CALL(MP_HF_ENTITY_ISACTIVE, mp__ent(e))); }
/* Removes the object and its children after this frame's callbacks. */
static inline void mp_destroy(MpEntity e) { MP__CALL(MP_HF_ENTITY_DESTROY, mp__ent(e)); }

static inline MpVec3 mp_position(MpEntity e) { return mp__get_vec3(e, MP__POSITION); }
static inline MpVec3 mp_world_position(MpEntity e) { return mp__get_vec3(e, MP__WORLD_POSITION); }
static inline MpVec3 mp_rotation(MpEntity e) { return mp__get_vec3(e, MP__ROTATION); } /* euler degrees */
static inline MpVec3 mp_scale_of(MpEntity e) { return mp__get_vec3(e, MP__SCALE); }
static inline void mp_set_position(MpEntity e, MpVec3 v) { mp__set_vec3(e, MP__POSITION, v); }
static inline void mp_set_rotation(MpEntity e, MpVec3 degrees) { mp__set_vec3(e, MP__ROTATION, degrees); }
static inline void mp_set_scale(MpEntity e, MpVec3 v) { mp__set_vec3(e, MP__SCALE, v); }
static inline void mp_translate(MpEntity e, MpVec3 delta) { mp_set_position(e, mp_vec3_add(mp_position(e), delta)); }
static inline void mp_rotate(MpEntity e, MpVec3 degrees) { mp_set_rotation(e, mp_vec3_add(mp_rotation(e), degrees)); }

/* ── Input ─────────────────────────────────────────────────────────────────
 * Key names: "W", "Space", "Left", ...  Buttons: "Cross", "Circle", "Start",
 * ... (the PS1 pad, mapped in Preferences). Axes: "Horizontal", "Vertical",
 * "LookX", "LookY". */
static inline bool mp_key(const char* key) { return mp__b(MP__CALL(MP_HF_INPUT_GETKEY, mp__str(key))); }
static inline bool mp_key_down(const char* key) { return mp__b(MP__CALL(MP_HF_INPUT_GETKEYDOWN, mp__str(key))); }
static inline bool mp_key_up(const char* key) { return mp__b(MP__CALL(MP_HF_INPUT_GETKEYUP, mp__str(key))); }
static inline bool mp_button(const char* button) { return mp__b(MP__CALL(MP_HF_INPUT_GETBUTTON, mp__str(button))); }
static inline bool mp_button_down(const char* button) { return mp__b(MP__CALL(MP_HF_INPUT_GETBUTTONDOWN, mp__str(button))); }
static inline bool mp_button_up(const char* button) { return mp__b(MP__CALL(MP_HF_INPUT_GETBUTTONUP, mp__str(button))); }
static inline float mp_axis(const char* axis) { return mp__f(MP__CALL(MP_HF_INPUT_GETAXIS, mp__str(axis))); }
static inline float mp_mouse_delta_x(void) { return mp__f(MP__CALL0(MP_HF_INPUT_MOUSEDELTAX)); }
static inline float mp_mouse_delta_y(void) { return mp__f(MP__CALL0(MP_HF_INPUT_MOUSEDELTAY)); }
static inline void mp_set_cursor_locked(bool locked) { MP__CALL(MP_HF_INPUT_SETCURSORLOCKED, mp__bool(locked)); }
static inline bool mp_cursor_locked(void) { return mp__b(MP__CALL0(MP_HF_INPUT_GETCURSORLOCKED)); }

/* ── Physics (on this object's Rigidbody / character controller) ───────── */

/* Desired velocity in m/s, for a character controller. */
static inline void mp_move(MpVec3 velocity) {
    MP__CALL(MP_HF_PHYSICS_MOVE, mp__num(velocity.x), mp__num(velocity.y), mp__num(velocity.z));
}
static inline void mp_move_kinematic(MpVec3 velocity) {
    MP__CALL(MP_HF_PHYSICS_MOVEKINEMATIC, mp__num(velocity.x), mp__num(velocity.y), mp__num(velocity.z));
}
static inline bool mp_is_grounded(void) { return mp__b(MP__CALL0(MP_HF_PHYSICS_ISGROUNDED)); }
static inline bool mp_is_grounded_within(float distance) { return mp__b(MP__CALL(MP_HF_PHYSICS_ISGROUNDEDWITHIN, mp__num(distance))); }
static inline void mp_use_character_controller(void) { MP__CALL0(MP_HF_PHYSICS_USECHARACTERCONTROLLER); }
static inline void mp_use_kinematic_controller(void) { MP__CALL0(MP_HF_PHYSICS_USEKINEMATICCONTROLLER); }
/* The first object hit, or MP_NO_ENTITY. */
static inline MpEntity mp_raycast(MpVec3 origin, MpVec3 direction, float max_distance) {
    MpValue hit = MP__CALL(MP_HF_PHYSICS_RAYCAST, mp__num(origin.x), mp__num(origin.y), mp__num(origin.z),
                           mp__num(direction.x), mp__num(direction.y), mp__num(direction.z), mp__num(max_distance));
    return hit.tag == MP_ENTITY ? hit.entity : mp_entity_from_id((uint32_t)mp__f(hit));
}

/* ── Animator (on an object; use mp_self() for this one) ───────────────── */

static inline void mp_anim_set_float(MpEntity e, const char* name, float value) { MP__CALL(MP_HF_ANIMATOR_SETFLOAT, mp__ent(e), mp__str(name), mp__num(value)); }
static inline void mp_anim_set_bool(MpEntity e, const char* name, bool value) { MP__CALL(MP_HF_ANIMATOR_SETBOOL, mp__ent(e), mp__str(name), mp__bool(value)); }
static inline void mp_anim_set_int(MpEntity e, const char* name, int value) { MP__CALL(MP_HF_ANIMATOR_SETINT, mp__ent(e), mp__str(name), mp__num((float)value)); }
static inline void mp_anim_trigger(MpEntity e, const char* name) { MP__CALL(MP_HF_ANIMATOR_SETTRIGGER, mp__ent(e), mp__str(name)); }
static inline void mp_anim_trigger_held(MpEntity e, const char* name) { MP__CALL(MP_HF_ANIMATOR_SETTRIGGERHELD, mp__ent(e), mp__str(name)); }
static inline void mp_anim_release_trigger(MpEntity e, const char* name) { MP__CALL(MP_HF_ANIMATOR_RELEASETRIGGER, mp__ent(e), mp__str(name)); }
/* 0..1 through the named state, or -1 when it is not playing. */
static inline float mp_anim_normalized_time(MpEntity e, const char* state) { return mp__f(MP__CALL(MP_HF_ANIMATOR_GETNORMALIZEDTIME, mp__ent(e), mp__str(state))); }

/* ── Audio (the AudioSource on an object) ──────────────────────────────── */

static inline void mp_audio_play(MpEntity e) { MP__CALL(MP_HF_AUDIOSOURCE_PLAY, mp__audio(e)); }
static inline void mp_audio_stop(MpEntity e) { MP__CALL(MP_HF_AUDIOSOURCE_STOP, mp__audio(e)); }
static inline void mp_audio_pause(MpEntity e) { MP__CALL(MP_HF_AUDIOSOURCE_PAUSE, mp__audio(e)); }
static inline void mp_audio_resume(MpEntity e) { MP__CALL(MP_HF_AUDIOSOURCE_UNPAUSE, mp__audio(e)); }
static inline void mp_audio_set_clip(MpEntity e, MpAudioClip clip) { MP__CALL(MP_HF_AUDIOSOURCE_SETCLIP, mp__audio(e), mp__str(clip.path)); }
static inline void mp_audio_set_volume(MpEntity e, float volume) { MP__CALL(MP_HF_AUDIOSOURCE_SETVOLUME, mp__audio(e), mp__num(volume)); }
static inline void mp_audio_set_loop(MpEntity e, bool loop) { MP__CALL(MP_HF_AUDIOSOURCE_SETLOOP, mp__audio(e), mp__bool(loop)); }
static inline void mp_audio_set_mute(MpEntity e, bool mute) { MP__CALL(MP_HF_AUDIOSOURCE_SETMUTE, mp__audio(e), mp__bool(mute)); }
/* Sets the clip and plays it on this object's AudioSource. */
static inline void mp_audio_play_clip(MpAudioClip clip) {
    MpEntity self = mp_self();
    mp_audio_set_clip(self, clip);
    mp_audio_play(self);
}

/* ── Camera ────────────────────────────────────────────────────────────── */

/* Third-person follow of this object by camera; returns false without one. */
static inline bool mp_camera_follow(MpEntity camera, float yaw, float distance, float height,
                                    float look_height, float sharpness, float pitch_offset) {
    return mp__b(MP__CALL(MP_HF_CAMERA_FOLLOW, mp__num((float)camera.handle), mp__num(yaw), mp__num(distance),
                          mp__num(height), mp__num(look_height), mp__num(sharpness), mp__num(pitch_offset)));
}
/* Tilts camera by delta degrees within [min, max]; returns the new pitch. */
static inline float mp_camera_rotate_pitch(MpEntity camera, float delta, float min_pitch, float max_pitch) {
    return mp__f(MP__CALL(MP_HF_CAMERA_ROTATEPITCH, mp__num((float)camera.handle), mp__num(delta),
                          mp__num(min_pitch), mp__num(max_pitch)));
}
static inline float mp_camera_yaw(void) { return mp__f(MP__CALL0(MP_HF_CAMERA_YAW)); }
/* The active camera's right / forward directions, flattened onto the ground. */
static inline MpVec3 mp_camera_right(void) {
    return mp_vec3(mp__f(MP__CALL0(MP_HF_CAMERA_RIGHTX)), 0, mp__f(MP__CALL0(MP_HF_CAMERA_RIGHTZ)));
}
static inline MpVec3 mp_camera_forward(void) {
    return mp_vec3(mp__f(MP__CALL0(MP_HF_CAMERA_FORWARDX)), 0, mp__f(MP__CALL0(MP_HF_CAMERA_FORWARDZ)));
}

/* ── Scenes, prefabs and pools ─────────────────────────────────────────── */

static inline void mp_load_scene(const char* path) { MP__CALL(MP_HF_SCENE_LOAD, mp__str(path)); }
static inline void mp_load_scene_index(int build_index) { MP__CALL(MP_HF_SCENE_LOADBUILDINDEX, mp__num((float)build_index)); }
static inline void mp_quit(void) { MP__CALL0(MP_HF_APPLICATION_QUIT); }
/* The PS1 bakes copies at build time: reserve them with mp_prewarm. */
static inline int mp_prewarm(MpPrefab prefab, int count) { return (int)mp__f(MP__CALL(MP_HF_SCENE_PREWARM, mp__str(prefab.path), mp__num((float)count))); }
static inline MpEntity mp_spawn(MpPrefab prefab, MpVec3 position) {
    return mp__e(MP__CALL(MP_HF_SCENE_SPAWN, mp__str(prefab.path), mp__num(position.x), mp__num(position.y), mp__num(position.z)));
}
/* Pools of pre-placed objects named "Road", "Road.1", ... */
static inline int mp_pool_register(const char* name) { return (int)mp__f(MP__CALL(MP_HF_POOL_REGISTER, mp__str(name))); }
static inline MpEntity mp_pool_acquire(const char* name) { return mp__e(MP__CALL(MP_HF_POOL_ACQUIRE, mp__str(name))); }
static inline void mp_pool_release(MpEntity e) { MP__CALL(MP_HF_POOL_RELEASE, mp__ent(e)); }
static inline int mp_pool_count(const char* name) { return (int)mp__f(MP__CALL(MP_HF_POOL_COUNT, mp__str(name))); }

/* ── Saves (PC: JSON under project/saves, PS1: memory card) ────────────────── */

static inline void mp_save_set_int(const char* key, int value) { MP__CALL(MP_HF_SAVE_SETINT, mp__str(key), mp__num((float)value)); }
static inline int mp_save_get_int(const char* key, int fallback) { return (int)mp__f(MP__CALL(MP_HF_SAVE_GETINT, mp__str(key), mp__num((float)fallback))); }
static inline void mp_save_set_float(const char* key, float value) { MP__CALL(MP_HF_SAVE_SETFLOAT, mp__str(key), mp__num(value)); }
static inline float mp_save_get_float(const char* key, float fallback) { return mp__f(MP__CALL(MP_HF_SAVE_GETFLOAT, mp__str(key), mp__num(fallback))); }
static inline void mp_save_set_bool(const char* key, bool value) { MP__CALL(MP_HF_SAVE_SETBOOL, mp__str(key), mp__bool(value)); }
static inline bool mp_save_get_bool(const char* key, bool fallback) { return mp__b(MP__CALL(MP_HF_SAVE_GETBOOL, mp__str(key), mp__bool(fallback))); }
static inline void mp_save_set_string(const char* key, const char* value) { MP__CALL(MP_HF_SAVE_SETSTRING, mp__str(key), mp__str(value)); }
/* The text stays valid until the next engine call that returns text. */
static inline const char* mp_save_get_string(const char* key, const char* fallback) {
    MpValue v = MP__CALL(MP_HF_SAVE_GETSTRING, mp__str(key), mp__str(fallback));
    return v.tag == MP_STRING && v.text ? v.text : fallback;
}
static inline bool mp_save_write(const char* slot) { return mp__b(MP__CALL(MP_HF_SAVE_WRITE, mp__str(slot))); }
static inline bool mp_save_read(const char* slot) { return mp__b(MP__CALL(MP_HF_SAVE_READ, mp__str(slot))); }

/* ── UI (Text / Image components) ──────────────────────────────────────── */

static inline void mp_ui_set_text(MpEntity e, const char* text) { MP__CALL(MP_HF_UI_SETTEXT, mp__ent(e), mp__str(text)); }
static inline void mp_ui_set_text_visible(MpEntity e, bool visible) { MP__CALL(MP_HF_UI_SETTEXTVISIBLE, mp__ent(e), mp__bool(visible)); }
static inline void mp_ui_set_image_visible(MpEntity e, bool visible) { MP__CALL(MP_HF_UI_SETIMAGEVISIBLE, mp__ent(e), mp__bool(visible)); }
static inline void mp_ui_set_color(MpEntity e, float r, float g, float b, float a) {
    MP__CALL(MP_HF_UI_SETCOLOR, mp__ent(e), mp__num(r), mp__num(g), mp__num(b), mp__num(a));
}

/* ── Coroutines ────────────────────────────────────────────────────────────
 * Steps that span frames, written top to bottom. Keep an MpCoro in the
 * component and run the routine from _update; local variables do not
 * survive a wait, so keep state in the component:
 *
 *     MpCoro blink;   // in the struct
 *
 *     static void blink_routine(Lamp* self, float dt) {
 *         MP_CORO_BEGIN(&self->blink, dt);
 *         for (self->_i = 0; self->_i < 3; self->_i++) {
 *             mp_set_active(self->bulb, false);
 *             MP_WAIT_SECONDS(0.5f);
 *             mp_set_active(self->bulb, true);
 *             MP_WAIT_SECONDS(0.5f);
 *         }
 *         MP_CORO_END();
 *     }
 *
 * MP_CORO_RESTART(&self->blink) starts it again from the top. */
typedef struct MpCoro { int line; float wait; } MpCoro;
#define MP_CORO_BEGIN(coro, dt) \
    MpCoro* mp__co = (coro); \
    if (mp__co->wait > 0.0f && (mp__co->wait -= (dt)) > 0.0f) return; \
    mp__co->wait = 0.0f; \
    switch (mp__co->line) { case 0:
#define MP_YIELD() do { mp__co->line = __LINE__; return; case __LINE__:; } while (0)
#define MP_WAIT_SECONDS(seconds) do { mp__co->wait = (seconds); MP_YIELD(); } while (0)
#define MP_WAIT_UNTIL(condition) do { mp__co->line = __LINE__; case __LINE__: if (!(condition)) return; } while (0)
#define MP_CORO_END() } mp__co->line = -1; return
#define MP_CORO_RESTART(coro) ((coro)->line = 0, (coro)->wait = 0.0f)
#define MP_CORO_DONE(coro) ((coro)->line == -1)

#endif /* MIPSYNC_HOST_SIDE */

#ifdef __cplusplus
}
#endif
#endif /* MIPSYNC_H */
