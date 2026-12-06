/* SPDX-License-Identifier: MIT */
/* C scripts on the PS1: the engine side of <mipsync.h>.
 *
 * Every mp_* call that is not plain math goes through host_dispatch, the same
 * built-ins Mips# scripts use, so both languages behave alike. Objects are
 * one-based runtime handles (scene index + 1), as in exported object fields. */
#include "mipsync_c.h"
#include "native_ops.h"
#include "host.h"
#include "scene.h"
#include "scripts_data.h"
#include <mipsync_glue.h>
#include <psxgpu.h>

#ifndef MIPSYNC_C_HEAP_BYTES
#define MIPSYNC_C_HEAP_BYTES 8192
#endif

static vm_state* s_vm;
static script_instance* s_inst;
static uint32_t s_heap_words[(MIPSYNC_C_HEAP_BYTES + 3) / 4];
static size_t s_heap_used;

static fix16_t to_q16(float f) { return (fix16_t)(f * 65536.0f + (f >= 0.0f ? 0.5f : -0.5f)); }
static float from_q16(fix16_t v) { return (float)v / 65536.0f; }

static const ps1_entity* entity_of(MpEntity e) {
    return e.handle ? ps1_scene_entity(e.handle - 1u) : 0;
}

static host_value to_host(const MpValue* v) {
    host_value h = make_nil();
    switch (v->tag) {
    case MP_NUMBER: return make_num(to_q16(v->number));
    case MP_BOOL: return make_bool(v->number != 0.0f);
    case MP_STRING: h.tag = HOST_VAL_NATIVE_STRING; h.text = v->text ? v->text : ""; return h;
    case MP_ENTITY:
        return entity_of(v->entity) ? make_host(HOST_REF_ENTITY, (uint16_t)(v->entity.handle - 1u), 0) : h;
    case MP_AUDIO_SOURCE:
        return entity_of(v->entity) ? make_host(HOST_REF_AUDIO_SOURCE, (uint16_t)(v->entity.handle - 1u), 0) : h;
    case MP_VEC3:
        return vm_make_vec3(to_q16(v->vec.x), to_q16(v->vec.y), to_q16(v->vec.z));
    default: return h;
    }
}

static MpValue from_host(host_value h) {
    MpValue v = { .tag = MP_NIL };
    switch (h.tag) {
    case HOST_VAL_NUMBER: v.tag = MP_NUMBER; v.number = from_q16(h.ival); break;
    case HOST_VAL_BOOL: v.tag = MP_BOOL; v.number = h.ival ? 1.0f : 0.0f; break;
    case HOST_VAL_STRING:
    case HOST_VAL_NATIVE_STRING: v.tag = MP_STRING; v.text = vm_value_string(s_vm, h); break;
    case HOST_VAL_VEC3:
        v.tag = MP_VEC3;
        v.vec.x = from_q16(h.vector[0]); v.vec.y = from_q16(h.vector[1]); v.vec.z = from_q16(h.vector[2]);
        break;
    case HOST_VAL_HOST:
        if (h.ref.kind != HOST_REF_NONE && ps1_scene_entity(h.ref.entity_idx)) {
            v.tag = MP_ENTITY;
            v.entity.handle = (uint32_t)h.ref.entity_idx + 1u;
        }
        break;
    default: break;
    }
    return v;
}

MpValue mp__call(int id, int argc, const MpValue* argv) {
    MpValue result = { .tag = MP_NIL };
    uint32_t base;
    int i;
    if (!s_vm || argc < 0 || argc > VM_STACK_CAP) return result;
    base = s_vm->sp;
    for (i = 0; i < argc; ++i) vm_push(s_vm, to_host(&argv[i]));
    host_dispatch(s_vm, (uint16_t)id, (uint8_t)argc);
    if (s_vm->sp > base) result = from_host(vm_pop(s_vm));
    s_vm->sp = base;
    return result;
}

MpEntity mp_self(void) {
    MpEntity e = { s_inst ? (uint32_t)s_inst->entity_index + 1u : 0u };
    return e;
}

float mp_delta_time(void) { return mp__f(mp__call(MP_HF_TIME_DELTATIME, 0, 0)); }

float mp_time(void) {
    return (float)VSync(-1) / (GetVideoMode() == MODE_PAL ? 50.0f : 60.0f);
}

MpVec3 mp__get_vec3(MpEntity e, int member) {
    MpVec3 v = { 0, 0, 0 };
    const ps1_entity* entity = entity_of(e);
    const fix16_t* source;
    if (!entity) return v;
    source = member == MP__ROTATION ? entity->rotation : member == MP__SCALE ? entity->scale : entity->position;
    v.x = from_q16(source[0]); v.y = from_q16(source[1]); v.z = from_q16(source[2]);
    return v;
}

void mp__set_vec3(MpEntity e, int member, MpVec3 v) {
    ps1_entity* entity = e.handle ? ps1_scene_mutable_entity(e.handle - 1u) : 0;
    fix16_t* target;
    if (!entity) return;
    target = member == MP__ROTATION ? entity->rotation : member == MP__SCALE ? entity->scale : entity->position;
    target[0] = to_q16(v.x); target[1] = to_q16(v.y); target[2] = to_q16(v.z);
}

void* mp__script(MpEntity e, const char* type) {
    unsigned int i;
    if (!s_vm || !e.handle || !type) return 0;
    for (i = 0; i < s_vm->instance_count; ++i) {
        script_instance* inst = &s_vm->instances[i];
        if (inst->c_state && inst->entity_index + 1u == e.handle && inst->module &&
            strcmp(inst->module->class_name, type) == 0)
            return inst->c_state;
    }
    return 0;
}

bool mp_is_valid(MpEntity e) {
    const ps1_entity* entity = entity_of(e);
    return entity && !ps1_scene_destroy_pending(e.handle - 1u) && !ps1_scene_source_id_destroyed(entity->id);
}

uint32_t mp_entity_id(MpEntity e) {
    const ps1_entity* entity = entity_of(e);
    return entity ? entity->id : 0u;
}

void mp__log(int level, const char* text) {
    (void)level;
    host_log(text ? text : "");
}

void* mp_scene_alloc(size_t bytes) {
    const size_t words = (bytes + 3u) / 4u;
    void* block;
    if (s_heap_used + words > sizeof(s_heap_words) / 4u) {
        host_log("mp_scene_alloc: out of script memory (MIPSYNC_C_HEAP_BYTES)");
        return 0;
    }
    block = &s_heap_words[s_heap_used];
    s_heap_used += words;
    memset(block, 0, words * 4u);
    return block;
}

/* ── Math (the PS1 has no FPU and PSn00bSDK no libm) ─────────────────────── */

float mp_sqrt(float x) {
    union { float f; uint32_t u; } bits;
    float y;
    int i;
    if (x <= 0.0f) return 0.0f;
    bits.f = x;
    bits.u = (bits.u >> 1) + 0x1fc00000u;
    y = bits.f;
    for (i = 0; i < 3; ++i) y = 0.5f * (y + x / y);
    return y;
}

float mp_sin(float x) {
    const float two_pi = 6.28318530718f;
    float x2;
    int k = (int)(x / two_pi);
    x -= (float)k * two_pi;
    if (x > MP_PI) x -= two_pi;
    else if (x < -MP_PI) x += two_pi;
    /* Fold into [-pi/2, pi/2], where the odd polynomial is accurate. */
    if (x > MP_PI * 0.5f) x = MP_PI - x;
    else if (x < -MP_PI * 0.5f) x = -MP_PI - x;
    x2 = x * x;
    return x * (1.0f - x2 * (1.0f / 6.0f - x2 * (1.0f / 120.0f - x2 * (1.0f / 5040.0f - x2 / 362880.0f))));
}

float mp_cos(float x) { return mp_sin(x + MP_PI * 0.5f); }

float mp_atan2(float y, float x) {
    float ax = mp_abs(x), ay = mp_abs(y), a, s, r;
    if (ax == 0.0f && ay == 0.0f) return 0.0f;
    a = (ax < ay ? ax : ay) / (ax > ay ? ax : ay);
    s = a * a;
    r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = MP_PI * 0.5f - r;
    if (x < 0.0f) r = MP_PI - r;
    return y < 0.0f ? -r : r;
}

/* ── printf-style formatting with %f (PSn00bSDK's printf has none) ──────── */

typedef struct { char* out; size_t size; size_t length; } fmt_sink;

static void put(fmt_sink* s, char c) {
    if (s->length + 1 < s->size) s->out[s->length] = c;
    s->length++;
}

static void put_padded(fmt_sink* s, const char* text, size_t length, int width, int left, char pad) {
    int fill = width > (int)length ? width - (int)length : 0;
    size_t i;
    if (!left && pad == '0' && length && (text[0] == '-' || text[0] == '+')) {
        put(s, text[0]);
        ++text; --length;
    }
    if (!left) while (fill-- > 0) put(s, pad);
    for (i = 0; i < length; ++i) put(s, text[i]);
    if (left) while (fill-- > 0) put(s, ' ');
}

static size_t format_unsigned(char* buf, unsigned long long v, unsigned base, int upper) {
    char tmp[24];
    size_t n = 0, i;
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    do { tmp[n++] = digits[v % base]; v /= base; } while (v);
    for (i = 0; i < n; ++i) buf[i] = tmp[n - 1 - i];
    return n;
}

static size_t format_double(char* buf, double v, int precision, char sign) {
    size_t n = 0;
    unsigned long long whole, scale = 1, fraction;
    int i;
    if (v != v) { buf[0] = 'n'; buf[1] = 'a'; buf[2] = 'n'; return 3; }
    if (v < 0) { buf[n++] = '-'; v = -v; }
    else if (sign) buf[n++] = sign;
    if (v > 1e18) { buf[n++] = 'i'; buf[n++] = 'n'; buf[n++] = 'f'; return n; }
    if (precision > 9) precision = 9;
    for (i = 0; i < precision; ++i) scale *= 10u;
    whole = (unsigned long long)v;
    fraction = (unsigned long long)((v - (double)whole) * (double)scale + 0.5);
    if (fraction >= scale) { ++whole; fraction -= scale; }
    n += format_unsigned(buf + n, whole, 10, 0);
    if (precision > 0) {
        char digits[12];
        size_t count = format_unsigned(digits, fraction, 10, 0);
        buf[n++] = '.';
        for (i = (int)count; i < precision; ++i) buf[n++] = '0';
        for (i = 0; i < (int)count; ++i) buf[n++] = digits[i];
    }
    return n;
}

int mp__vformat(char* out, size_t size, const char* format, va_list args) {
    fmt_sink sink = { out, size, 0 };
    const char* p = format ? format : "";
    while (*p) {
        int left = 0, width = 0, precision = -1, longs = 0;
        char pad = ' ', sign = 0, buf[48];
        size_t n = 0;
        if (*p != '%') { put(&sink, *p++); continue; }
        ++p;
        for (;; ++p) {
            if (*p == '-') left = 1;
            else if (*p == '0') pad = '0';
            else if (*p == '+') sign = '+';
            else if (*p == ' ') { if (!sign) sign = ' '; }
            else break;
        }
        if (*p == '*') { width = va_arg(args, int); ++p; }
        else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        if (*p == '.') {
            ++p;
            precision = 0;
            if (*p == '*') { precision = va_arg(args, int); ++p; }
            else while (*p >= '0' && *p <= '9') precision = precision * 10 + (*p++ - '0');
        }
        while (*p == 'l' || *p == 'h' || *p == 'z') { if (*p == 'l') ++longs; ++p; }
        switch (*p) {
        case 'd': case 'i': {
            long long v = longs >= 2 ? va_arg(args, long long) : longs ? va_arg(args, long) : va_arg(args, int);
            unsigned long long magnitude = v < 0 ? (unsigned long long)(-(v + 1)) + 1u : (unsigned long long)v;
            if (v < 0) buf[n++] = '-';
            else if (sign) buf[n++] = sign;
            n += format_unsigned(buf + n, magnitude, 10, 0);
            put_padded(&sink, buf, n, width, left, pad);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            unsigned long long v = longs >= 2 ? va_arg(args, unsigned long long)
                                 : longs ? va_arg(args, unsigned long) : va_arg(args, unsigned int);
            n = format_unsigned(buf, v, *p == 'u' ? 10u : *p == 'o' ? 8u : 16u, *p == 'X');
            put_padded(&sink, buf, n, width, left, pad);
            break;
        }
        case 'p':
            buf[n++] = '0'; buf[n++] = 'x';
            n += format_unsigned(buf + n, (unsigned long long)(uintptr_t)va_arg(args, void*), 16, 0);
            put_padded(&sink, buf, n, width, left, ' ');
            break;
        case 'f': case 'F': case 'g': case 'G': case 'e': case 'E':
            n = format_double(buf, va_arg(args, double), precision < 0 ? (*p == 'g' || *p == 'G' ? 3 : 6) : precision, sign);
            put_padded(&sink, buf, n, width, left, pad);
            break;
        case 'c': buf[0] = (char)va_arg(args, int); put_padded(&sink, buf, 1, width, left, ' '); break;
        case 's': {
            const char* s = va_arg(args, const char*);
            size_t length = 0;
            if (!s) s = "(null)";
            while (s[length] && (precision < 0 || (int)length < precision)) ++length;
            put_padded(&sink, s, length, width, left, ' ');
            break;
        }
        case '%': put(&sink, '%'); break;
        case 0: --p; break;
        default: put(&sink, '%'); put(&sink, *p); break;
        }
        ++p;
    }
    if (size) out[sink.length < size ? sink.length : size - 1] = 0;
    return (int)sink.length;
}

/* ── Binding and events (called from main.c and scripts_data.c) ──────────── */

void mipsync_c_reset(void) {
    unsigned int i;
    for (i = 0; i < g_mipsync_script_count; ++i) {
        const MpPs1Module* module = (const MpPs1Module*)g_mipsync_scripts[i].c_module;
        if (module && module->used) *module->used = 0;
    }
    s_heap_used = 0;
}

void mipsync_c_bind(script_instance* inst, const ps1_script_binding* binding) {
    const MpPs1Module* module = inst && inst->module ? (const MpPs1Module*)inst->module->c_module : 0;
    void* state;
    if (!inst) return;
    inst->c_state = 0;
    if (!module) return;
    if (*module->used >= module->capacity) {
        host_log("C script: more objects than the build reserved");
        return;
    }
    state = (uint8_t*)module->pool + (size_t)(*module->used)++ * module->size;
    module->init(state, (const int32_t*)binding->fields, binding->asset_paths);
    inst->c_state = state;
}

int mipsync_c_invoke(vm_state* vm, script_instance* inst, int method) {
    const MpPs1Module* module = inst && inst->module ? (const MpPs1Module*)inst->module->c_module : 0;
    vm_state* previous_vm = s_vm;
    script_instance* previous_inst = s_inst;
    MpCallArgs args;
    if (!module || !inst->c_state || method < 0 || (uint32_t)method >= module->method_count) return 0;
    s_vm = vm;
    s_inst = inst;
    args.dt = mp_delta_time();
    {
        const MpValue other = mp__call(MP_HF_PHYSICS_OTHERENTITYID, 0, 0);
        const uint32_t id = (uint32_t)mp__f(other);
        args.other = id ? mp_entity_from_id(id) : MP_NO_ENTITY;
    }
    module->methods[method].entry(inst->c_state, &args);
    s_vm = previous_vm;
    s_inst = previous_inst;
    return 1;
}
