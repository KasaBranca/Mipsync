#include "host.h"
#include "vm.h"
#include "fixedp.h"
#include "input.h"
#include "pad_mapping.h"
#include "physics.h"
#include "scene.h"
#include "scene_loader.h"
#include "ui.h"
#include "audio.h"
#include "save.h"
#include "application.h"
#include "../generated/scene_catalog.h"
#ifndef MIPSYNC_SAVE_GAME_ID
#define MIPSYNC_SAVE_GAME_ID "Mipsync"
#endif

#include <psxgpu.h>
#include <psxapi.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#define LOG_LINES 12
#define LOG_COLS  40

static char     s_log[LOG_LINES][LOG_COLS + 1];
static uint32_t s_log_head;   /* next write slot */
static uint32_t s_log_count;
static fix16_t  s_delta_q16_16 = FIX16_ONE / 60; /* assume 60 Hz field rate */
static uint32_t s_other_entity_id;
static int s_cursor_locked;

typedef struct {
    char     name[VM_NAME_LEN];
    uint16_t indices[VM_POOL_MEMBER_CAP];
    uint8_t  count;
} ps1_runtime_pool;

static ps1_runtime_pool s_pools[VM_POOL_CAP];
static int s_pool_count;
static uint16_t s_pool_spawn[VM_POOL_MEMBER_CAP];
static uint16_t s_pool_despawn[VM_POOL_MEMBER_CAP];
static int s_pool_spawn_count;
static int s_pool_despawn_count;

void host_set_physics_other_entity_id(uint32_t id) { s_other_entity_id = id; }

void host_init(void) {
    ps1_save_init(MIPSYNC_SAVE_GAME_ID);
    ps1_save_restore_handoff();
    s_other_entity_id = 0;
    s_cursor_locked = 0;
    s_log_head = 0;
    s_log_count = 0;
    s_pool_count = 0;
    s_pool_spawn_count = 0;
    s_pool_despawn_count = 0;
    for (int i = 0; i < LOG_LINES; ++i) s_log[i][0] = 0;
}

int host_take_pool_spawn(uint16_t* out, int capacity) {
    int count = s_pool_spawn_count < capacity ? s_pool_spawn_count : capacity;
    int i;
    for (i = 0; i < count; ++i) out[i] = s_pool_spawn[i];
    s_pool_spawn_count = 0;
    return count;
}

int host_take_pool_despawn(uint16_t* out, int capacity) {
    int count = s_pool_despawn_count < capacity ? s_pool_despawn_count : capacity;
    int i;
    for (i = 0; i < count; ++i) out[i] = s_pool_despawn[i];
    s_pool_despawn_count = 0;
    return count;
}

void host_set_delta_q16_16(fix16_t dt) {
    s_delta_q16_16 = dt;
}

void host_log(const char* line) {
    if (!line) return;
    int n = 0;
    while (n < LOG_COLS && line[n]) {
        s_log[s_log_head][n] = line[n];
        ++n;
    }
    s_log[s_log_head][n] = 0;
    s_log_head = (s_log_head + 1) % LOG_LINES;
    if (s_log_count < LOG_LINES) ++s_log_count;
}

/* Format an unsigned uint into out, returning chars written (excluding NUL). */
static int fmt_uint_local(uint32_t v, char* out, int cap) {
    char tmp[12];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v > 0 && n < 11) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    int written = 0;
    for (int i = n - 1; i >= 0 && written < cap; --i) out[written++] = tmp[i];
    if (written < cap) out[written] = 0;
    return written;
}

int host_value_to_string(struct vm_state* vm, host_value v, char* out, int cap) {
    if (cap <= 0) return 0;
    switch (v.tag) {
        case HOST_VAL_NIL: {
            const char* k = "nil";
            int i = 0; while (i < cap - 1 && k[i]) { out[i] = k[i]; ++i; }
            out[i] = 0; return i;
        }
        case HOST_VAL_BOOL: {
            const char* k = v.ival ? "true" : "false";
            int i = 0; while (i < cap - 1 && k[i]) { out[i] = k[i]; ++i; }
            out[i] = 0; return i;
        }
        case HOST_VAL_NUMBER:
            return fix16_format((fix16_t)v.ival, out, cap);
        case HOST_VAL_STRING:
        case HOST_VAL_NATIVE_STRING: {
            const char* s = vm_value_string(vm,v);
            if (!s) { out[0] = 0; return 0; }
            int i = 0; while (i < cap - 1 && s[i]) { out[i] = s[i]; ++i; }
            out[i] = 0; return i;
        }
        case HOST_VAL_HOST: {
            const char* k = "<host>";
            int i = 0; while (i < cap - 1 && k[i]) { out[i] = k[i]; ++i; }
            out[i] = 0; return i;
        }
    }
    out[0] = 0; return 0;
}

void host_render(uint32_t frame_index, uint32_t scripts_loaded, uint32_t scripts_with_update) {
    char hdr[80];
    int n = 0;
    const char* head = "MIPSYNC ENGINE  scripts=";
    while (head[n] && n < 60) { hdr[n] = head[n]; ++n; }
    n += fmt_uint_local(scripts_loaded, hdr + n, 70 - n);
    if (n < 70) hdr[n++] = '/';
    n += fmt_uint_local(scripts_with_update, hdr + n, 70 - n);
    if (n < 70) hdr[n++] = ' ';
    if (n < 70) hdr[n++] = 'f';
    n += fmt_uint_local(frame_index, hdr + n, 70 - n);
    hdr[n] = 0;
    FntPrint(-1, "%s\n", hdr);
    FntPrint(-1, "----------------------\n");

    /* Print log lines in chronological order (oldest first). */
    uint32_t start = s_log_count < LOG_LINES ? 0 : s_log_head;
    for (uint32_t i = 0; i < s_log_count; ++i) {
        uint32_t idx = (start + i) % LOG_LINES;
        if (s_log[idx][0])
            FntPrint(-1, "%s\n", s_log[idx]);
    }
}

/* Pop helper: read N values from the VM stack into `out` (LIFO order
 * matches push order: out[0] is the FIRST argument the script pushed). */
static int pop_args(struct vm_state* vm, host_value* out, int n) {
    if (vm_stack_size(vm) < (uint32_t)n) return 0;
    for (int i = n - 1; i >= 0; --i) out[i] = vm_pop(vm);
    return 1;
}

static uint32_t ui_source_id(host_value target) {
    if (target.tag == HOST_VAL_NUMBER)
        return (uint32_t)(target.ival / FIX16_ONE);
    int index = vm_entity_index(target);
    const ps1_entity* entity = index >= 0 ? ps1_scene_entity((unsigned int)index) : 0;
    return entity ? entity->source_entity_id : 0;
}

static int host_is_string(host_value v) { return v.tag==HOST_VAL_STRING || v.tag==HOST_VAL_NATIVE_STRING; }

static void push_nil(struct vm_state* vm) {
    host_value v = { HOST_VAL_NIL, 0, 0 };
    vm_push(vm, v);
}

static void push_number(struct vm_state* vm, fix16_t f) {
    host_value v = { HOST_VAL_NUMBER, (int32_t)f, 0 };
    vm_push(vm, v);
}

static void push_bool(struct vm_state* vm, int b) {
    host_value v = { HOST_VAL_BOOL, b ? 1 : 0, 0 };
    vm_push(vm, v);
}

enum {
#define MIPSYNC_C_HOST_FUNC(cName, cppName, value) HF_##cName = value,
    MIPSYNC_HOST_FUNC_LIST(MIPSYNC_C_HOST_FUNC)
#undef MIPSYNC_C_HOST_FUNC
};

/* Fast fixed-point atan2 approximation. The result is in radians, matching
 * the desktop Mathf.Atan2 host call closely enough for facing interpolation. */
static fix16_t host_atan2(fix16_t y, fix16_t x) {
    const fix16_t pi_over_4 = (fix16_t)51472;  /* pi/4 in Q16.16 */
    const fix16_t three_pi_over_4 = (fix16_t)154416;
    const fix16_t abs_y = fix16_abs(y) + 1;
    fix16_t ratio;
    fix16_t angle;
    if (x >= 0) {
        ratio = fix16_div(x - abs_y, x + abs_y);
        angle = pi_over_4 - fix16_mul(pi_over_4, ratio);
    } else {
        ratio = fix16_div(x + abs_y, abs_y - x);
        angle = three_pi_over_4 - fix16_mul(pi_over_4, ratio);
    }
    return y < 0 ? fix16_neg(angle) : angle;
}

static fix16_t vector_length(int64_t x, int64_t y, int64_t z) {
    uint64_t square, result=0, bit=(uint64_t)1<<62;
    x/=4;y/=4;z/=4;square=(uint64_t)(x*x+y*y+z*z);
    while(bit>square)bit>>=2;
    while(bit){if(square>=result+bit){square-=result+bit;result=(result>>1)+bit;}else result>>=1;bit>>=2;}
    result*=4;return result>0x7fffffffULL?0x7fffffff:(fix16_t)result;
}

static void active_camera_planar_axes(fix16_t* right_x, fix16_t* right_z,
                                      fix16_t* forward_x, fix16_t* forward_z,
                                      fix16_t* yaw_out) {
    const int cam_idx = ps1_scene_camera_index();
    const ps1_entity* cam = cam_idx >= 0 ? ps1_scene_entity((unsigned int)cam_idx) : 0;
    fix16_t yaw = 0;
    fix16_t turn;
    fix16_t sy;
    fix16_t cy;
    if (cam)
        yaw = cam->rotation[1];
    turn = fix16_div(yaw, FIX16_FROM_INT(360));
    sy = fix16_sin(turn);
    cy = fix16_cos(turn);
    if (right_x) *right_x = cy;
    if (right_z) *right_z = fix16_neg(sy);
    if (forward_x) *forward_x = fix16_neg(sy);
    if (forward_z) *forward_z = fix16_neg(cy);
    if (yaw_out) *yaw_out = yaw;
}

static void pool_queue_event(uint16_t* queue, int* count, uint16_t index) {
    if (*count >= VM_POOL_MEMBER_CAP) return;
    queue[(*count)++] = index;
}

static void set_entity_active_recursive(unsigned int index, int active, int notify) {
    unsigned int i;
    ps1_entity* entity = ps1_scene_mutable_entity(index);
    if (!entity) return;
    const uint8_t inactive = (uint8_t)(active ? 0 : 1);
    const uint8_t meshEnabled = (uint8_t)(active ? 1 : 0);
    if (entity->inactive != inactive || entity->mesh_enabled != meshEnabled) {
        entity->inactive = inactive;
        entity->mesh_enabled = meshEnabled;
        if (notify)
            pool_queue_event(active ? s_pool_spawn : s_pool_despawn,
                             active ? &s_pool_spawn_count : &s_pool_despawn_count,
                             (uint16_t)index);
    }
    for (i = 0; i < ps1_scene_entity_count(); ++i) {
        const ps1_entity* child = ps1_scene_entity(i);
        if (child && child->parent_entity_index == (int16_t)index)
            set_entity_active_recursive(i, active, notify);
    }
}

static int find_pool(const char* name) {
    int i;
    if (!name) return -1;
    for (i = 0; i < s_pool_count; ++i)
        if (!strcmp(s_pools[i].name, name)) return i;
    return -1;
}

static int register_pool(const char* name) {
    int existing = find_pool(name);
    ps1_runtime_pool* pool;
    unsigned int i;
    size_t name_len;
    if (!name || !name[0]) return 0;
    if (existing >= 0) return (int)s_pools[existing].count;
    if (s_pool_count >= VM_POOL_CAP) return 0;
    pool = &s_pools[s_pool_count];
    memset(pool, 0, sizeof(*pool));
    name_len = strlen(name);
    if (name_len >= sizeof(pool->name)) name_len = sizeof(pool->name) - 1;
    memcpy(pool->name, name, name_len);
    pool->name[name_len] = 0;
    for (i = 0; i < ps1_scene_entity_count() && pool->count < VM_POOL_MEMBER_CAP; ++i) {
        const ps1_entity* entity = ps1_scene_entity(i);
        size_t entity_len;
        int matches;
        if (!entity || !entity->name) continue;
        entity_len = strlen(entity->name);
        matches = !strcmp(entity->name, name) ||
            (entity_len > name_len && !strncmp(entity->name, name, name_len) &&
             entity->name[name_len] == '.');
        if (!matches) continue;
        pool->indices[pool->count++] = (uint16_t)i;
        set_entity_active_recursive(i, 0, 0);
    }
    ++s_pool_count;
    return (int)pool->count;
}

int host_dispatch(struct vm_state* vm, uint16_t host_id, uint8_t argc) {
    host_value a[VM_STACK_CAP];
    if (argc > VM_STACK_CAP) {
        host_log("Host call argument capacity exceeded");
        for (int i = 0; i < argc; ++i) (void)vm_pop(vm);
        push_nil(vm);
        return 0;
    }
    if (!pop_args(vm, a, argc)) {
        host_log("[VM] stack underflow on host call");
        push_nil(vm);
        return 0;
    }

    switch (host_id) {
        case HF_UI_SET_TEXT:
            push_bool(vm,argc>=2&&host_is_string(a[1])&&ps1_ui_set_text(ui_source_id(a[0]),vm_value_string(vm,a[1])));return 1;
        case HF_UI_SET_TEXT_NUMBER: {
            char text[MIPSYNC_UI_TEXT_BYTES];
            int value = 0;
            int length;
            if (argc >= 2)
                value = a[1].tag == HOST_VAL_BOOL ? (a[1].ival != 0) : a[1].ival / FIX16_ONE;
            if (argc >= 3 && host_is_string(a[2])) {
                const char* format = vm_value_string(vm, a[2]);
                const char* slot = strstr(format, "{0}");
                length = slot ? snprintf(text, sizeof(text), "%.*s%d%s", (int)(slot - format), format, value, slot + 3)
                              : snprintf(text, sizeof(text), "%s", format);
            } else {
                length = snprintf(text, sizeof(text), "%d", value);
            }
            push_bool(vm, argc >= 2 && length >= 0 && (size_t)length < sizeof(text) &&
                ps1_ui_set_text(ui_source_id(a[0]), text));
            return 1;
        }
        case HF_UI_SET_COLOR: {
            uint8_t color[4];int i;
            for(i=0;i<4;++i){int v=argc>=5?(int)(((int64_t)a[i+1].ival*255)/FIX16_ONE):0;if(v<0)v=0;if(v>255)v=255;color[i]=(uint8_t)v;}
            push_bool(vm,argc>=5&&ps1_ui_set_color(ui_source_id(a[0]),color[0],color[1],color[2],color[3]));return 1;
        }
        case HF_UI_SET_IMAGE_VISIBLE:
            push_bool(vm, argc >= 2 &&
                ps1_ui_set_image_visible(ui_source_id(a[0]), a[1].ival != 0));
            return 1;
        case HF_UI_SET_TEXT_VISIBLE:
            push_bool(vm, argc >= 2 &&
                ps1_ui_set_text_visible(ui_source_id(a[0]), a[1].ival != 0));
            return 1;
        case HF_APPLICATION_QUIT:
            ps1_application_request_quit();push_nil(vm);return 1;
        case HF_SAVE_GET_INT:
        case HF_SAVE_GET_FLOAT:
        case HF_SAVE_GET_BOOL:
        case HF_SAVE_GET_STRING: {
            int type=host_id==HF_SAVE_GET_INT?PS1_SAVE_INT:host_id==HF_SAVE_GET_FLOAT?PS1_SAVE_FLOAT:host_id==HF_SAVE_GET_BOOL?PS1_SAVE_BOOL:PS1_SAVE_STRING;
            fix16_t number=argc>=2?(a[1].tag==HOST_VAL_BOOL?(a[1].ival?FIX16_ONE:0):a[1].ival):0;
            const char* text=argc>=2&&host_is_string(a[1])?vm_value_string(vm,a[1]):"";
            if(argc&&host_is_string(a[0]))ps1_save_get(vm_value_string(vm,a[0]),type,&number,&text);
            if(type==PS1_SAVE_STRING)vm_push(vm,vm_make_string(vm,text));
            else if(type==PS1_SAVE_BOOL)push_bool(vm,number!=0);
            else push_number(vm,number);
            return !vm->error;
        }
        case HF_SAVE_SET_INT:
        case HF_SAVE_SET_FLOAT:
        case HF_SAVE_SET_BOOL:
        case HF_SAVE_SET_STRING: {
            int type=host_id==HF_SAVE_SET_INT?PS1_SAVE_INT:host_id==HF_SAVE_SET_FLOAT?PS1_SAVE_FLOAT:host_id==HF_SAVE_SET_BOOL?PS1_SAVE_BOOL:PS1_SAVE_STRING;
            if(argc>=2&&host_is_string(a[0])&&(type!=PS1_SAVE_STRING||host_is_string(a[1]))){
                fix16_t number=a[1].tag==HOST_VAL_BOOL?(a[1].ival?FIX16_ONE:0):a[1].ival;
                if(type==PS1_SAVE_INT)number=(number/FIX16_ONE)*FIX16_ONE;
                if(type==PS1_SAVE_BOOL)number=number?FIX16_ONE:0;
                if(!ps1_save_set(vm_value_string(vm,a[0]),type,number,type==PS1_SAVE_STRING?vm_value_string(vm,a[1]):""))host_log("Save value exceeds PS1 capacity");
            }
            push_nil(vm);return 1;
        }
        case HF_SAVE_READ:
        case HF_SAVE_WRITE: {
            int ok=0;
            if(argc&&host_is_string(a[0]))ok=host_id==HF_SAVE_READ?ps1_save_read(vm_value_string(vm,a[0])):ps1_save_write(vm_value_string(vm,a[0]));
            if(!ok)host_log("Memory card save/read failed");
            push_bool(vm,ok);return 1;
        }
        case HF_SCENE_LOAD:
            push_bool(vm, argc >= 1 && host_is_string(a[0]) &&
                ps1_scene_request_load_path(vm_value_string(vm,a[0])));
            return 1;
        case HF_SCENE_LOAD_BUILD_INDEX:
            push_bool(vm, argc >= 1 && a[0].tag == HOST_VAL_NUMBER &&
                ps1_scene_request_load_index((int)((fix16_t)a[0].ival / FIX16_ONE)));
            return 1;
        case HF_LOG_INFO: {
            char buf[192];int used=0;
            buf[0]=0;
            for(unsigned i=0;i<argc && used<(int)sizeof(buf)-1;++i){
                if(i)buf[used++]=' ';
                used+=host_value_to_string(vm,a[i],buf+used,(int)sizeof(buf)-used);
            }
            host_log(buf);push_nil(vm);return 1;
        }
        case HF_TIME_DELTATIME:
            push_number(vm, s_delta_q16_16);
            return 1;
        case HF_MATHF_SIN:
            push_number(vm, fix16_sin_radians(argc >= 1 ? (fix16_t)a[0].ival : 0));
            return 1;
        case HF_MATHF_COS:
            push_number(vm, fix16_cos_radians(argc >= 1 ? (fix16_t)a[0].ival : 0));
            return 1;
        case HF_MATHF_SQRT:
            push_number(vm, fix16_sqrt(argc >= 1 ? (fix16_t)a[0].ival : 0));
            return 1;
        case HF_MATHF_ABS:
            push_number(vm, fix16_abs(argc >= 1 ? (fix16_t)a[0].ival : 0));
            return 1;
        case HF_MATHF_CLAMP:
            if (argc >= 3) {
                push_number(vm,
                    fix16_clamp((fix16_t)a[0].ival, (fix16_t)a[1].ival, (fix16_t)a[2].ival));
            } else {
                push_number(vm, argc >= 1 ? (fix16_t)a[0].ival : 0);
            }
            return 1;
        case HF_MATHF_ATAN2:
            push_number(vm, host_atan2(
                argc >= 1 ? (fix16_t)a[0].ival : 0,
                argc >= 2 ? (fix16_t)a[1].ival : 0));
            return 1;
        case HF_MATHF_MIN:
            push_number(vm, argc >= 2 && a[1].ival < a[0].ival ?
                (fix16_t)a[1].ival : (argc >= 1 ? (fix16_t)a[0].ival : 0));
            return 1;
        case HF_MATHF_MAX:
            push_number(vm, argc >= 2 && a[1].ival > a[0].ival ?
                (fix16_t)a[1].ival : (argc >= 1 ? (fix16_t)a[0].ival : 0));
            return 1;
        case HF_MATHF_LERP: {
            fix16_t av = argc >= 1 ? (fix16_t)a[0].ival : 0;
            fix16_t bv = argc >= 2 ? (fix16_t)a[1].ival : 0;
            fix16_t t = argc >= 3 ? fix16_clamp((fix16_t)a[2].ival, 0, FIX16_ONE) : 0;
            push_number(vm, av + fix16_mul(bv - av, t));
            return 1;
        }
        case HF_MATHF_FLOOR: {
            fix16_t v = argc >= 1 ? (fix16_t)a[0].ival : 0;
            push_number(vm, v & (fix16_t)0xFFFF0000);
            return 1;
        }
        case HF_MATHF_CEIL: {
            fix16_t v = argc >= 1 ? (fix16_t)a[0].ival : 0;
            push_number(vm, (v & 0xFFFF) ? ((v & (fix16_t)0xFFFF0000) + FIX16_ONE) : v);
            return 1;
        }
        case HF_MATHF_ROUND: {
            fix16_t v = argc >= 1 ? (fix16_t)a[0].ival : 0;
            push_number(vm, fix16_round(v));
            return 1;
        }
        case HF_MATHF_SIGN: {
            fix16_t v = argc >= 1 ? (fix16_t)a[0].ival : 0;
            push_number(vm, v < 0 ? -FIX16_ONE : (v > 0 ? FIX16_ONE : 0));
            return 1;
        }
        case HF_INPUT_GETKEY:
            if (argc >= 1 && host_is_string(a[0])) {
                const char* key = vm_value_string(vm,a[0]);
                push_number(vm, ps1_input_key_held(key) ? FIX16_ONE : 0);
            } else {
                push_number(vm, 0);
            }
            return 1;
        case HF_INPUT_GETKEYDOWN:
            if (argc >= 1 && host_is_string(a[0])) {
                const char* key = vm_value_string(vm,a[0]);
                push_number(vm, ps1_input_key_down(key) ? FIX16_ONE : 0);
            } else {
                push_number(vm, 0);
            }
            return 1;
        case HF_INPUT_GETKEYUP:
            if (argc >= 1 && host_is_string(a[0])) {
                const char* key = vm_value_string(vm,a[0]);
                push_number(vm, ps1_input_key_up(key) ? FIX16_ONE : 0);
            } else {
                push_number(vm, 0);
            }
            return 1;
        case HF_INPUT_GETBUTTON:
        case HF_INPUT_GETBUTTONDOWN:
        case HF_INPUT_GETBUTTONUP:
            if (argc >= 1 && host_is_string(a[0])) {
                const char* button=vm_value_string(vm,a[0]);
                int pressed=0;
                if (ps1_input_button_mask(button) || (button && strcmp(button,"QuickTurn")==0))
                    pressed=host_id==HF_INPUT_GETBUTTONDOWN ? ps1_input_key_down(button) :
                        host_id==HF_INPUT_GETBUTTONUP ? ps1_input_key_up(button) : ps1_input_key_held(button);
                push_number(vm,pressed ? FIX16_ONE : 0);
            } else push_number(vm,0);
            return 1;
        case HF_INPUT_GETAXIS:
            if (argc >= 1 && host_is_string(a[0])) {
                const char* axis = vm_value_string(vm,a[0]);
                const fix16_t value = ps1_input_axis_q16(axis);
                push_number(vm, value);
            } else {
                push_number(vm, 0);
            }
            return 1;
        case HF_INPUT_MOUSEDX:
            push_number(vm, ps1_input_look_delta_x_q16());
            return 1;
        case HF_INPUT_MOUSEDY:
            push_number(vm, ps1_input_look_delta_y_q16());
            return 1;
        case HF_INPUT_SETCURSORLOCK:
            if(argc)s_cursor_locked=a[0].ival!=0;
            push_nil(vm);
            return 1;
        case HF_INPUT_GETCURSORLOCK:
            push_bool(vm, s_cursor_locked);
            return 1;
        case HF_PHYSICS_RAYCAST: {
            fix16_t origin[3]={0,0,0},direction[3]={0,0,-FIX16_ONE};unsigned i;
            for(i=0;i<3;++i){if(argc>i)origin[i]=a[i].ival;if(argc>i+3)direction[i]=a[i+3].ival;}
            push_number(vm,FIX16_FROM_INT((int32_t)ps1_physics_raycast(origin,direction,argc>6?a[6].ival:1000*FIX16_ONE)));return 1;
        }
        case HF_PHYSICS_MOVE: {
            fix16_t vx = argc >= 1 ? (fix16_t)a[0].ival : 0;
            fix16_t vy = argc >= 2 ? (fix16_t)a[1].ival : 0;
            fix16_t vz = argc >= 3 ? (fix16_t)a[2].ival : 0;
            ps1_physics_set_active_entity((unsigned int)vm_instance_entity_index(vm));
            ps1_physics_move(vx, vy, vz, s_delta_q16_16);
            push_nil(vm);
            return 1;
        }
        case HF_PHYSICS_IS_GROUNDED:
            ps1_physics_set_active_entity((unsigned int)vm_instance_entity_index(vm));
            push_number(vm, ps1_physics_is_grounded() ? FIX16_ONE : 0);
            return 1;
        case HF_PHYSICS_IS_GROUNDED_WITHIN:
            ps1_physics_set_active_entity((unsigned int)vm_instance_entity_index(vm));
            push_number(vm, ps1_physics_is_grounded_within(
                argc >= 1 ? (fix16_t)a[0].ival : 0) ? FIX16_ONE : 0);
            return 1;
        case HF_PHYSICS_USE_CHARACTER_CONTROLLER:
        case HF_PHYSICS_USE_KINEMATIC_CONTROLLER:
            /* PS1 collider/controller data is already fixed by scene export.
             * Keep these lifecycle APIs source-compatible with desktop. */
            push_nil(vm);
            return 1;
        case HF_PHYSICS_MOVE_KINEMATIC: {
            fix16_t vx = argc >= 1 ? (fix16_t)a[0].ival : 0;
            fix16_t vy = argc >= 2 ? (fix16_t)a[1].ival : 0;
            fix16_t vz = argc >= 3 ? (fix16_t)a[2].ival : 0;
            ps1_physics_set_active_entity((unsigned int)vm_instance_entity_index(vm));
            ps1_physics_move_kinematic(vx, vy, vz, s_delta_q16_16);
            push_nil(vm);
            return 1;
        }
        case HF_ENTITY_FROM_ID:
        case HF_SCENE_FIND: {
            int index=-1; unsigned int i; host_value value={0};
            if(argc==1) {
                if(host_id==HF_ENTITY_FROM_ID) index=vm_entity_index(a[0]);
                else if(host_is_string(a[0])||a[0].tag==HOST_VAL_NATIVE_STRING)
                    for(i=0;i<ps1_scene_entity_count();++i) {
                        const ps1_entity* e=ps1_scene_entity(i);
                        if(e && e->name && !strcmp(e->name,vm_value_string(vm,a[0]))){index=(int)i;break;}
                    }
            }
            if(index>=0 && !ps1_scene_destroy_pending((unsigned)index)) {
                value.tag=HOST_VAL_HOST;value.ref.kind=HOST_REF_ENTITY;value.ref.entity_idx=(uint16_t)index;
            }
            vm_push(vm,value);return 1;
        }
        case HF_ENTITY_SET_ACTIVE: {
            int index = argc >= 1 ? vm_entity_index(a[0]) : -1;
            int active = argc >= 2 && a[1].ival != 0;
            if (index >= 0) {
                if (argc < 3 || a[2].ival != 0)
                    set_entity_active_recursive((unsigned)index, active, 1);
                else {
                    ps1_entity* entity = ps1_scene_mutable_entity((unsigned int)index);
                    if (entity) entity->inactive = !active;
                }
            }
            push_bool(vm, index >= 0);
            return 1;
        }
        case HF_ENTITY_IS_ACTIVE: {
            int index = argc >= 1 ? vm_entity_index(a[0]) : -1;
            const ps1_entity* entity = index >= 0 ? ps1_scene_entity((unsigned)index) : 0;
            push_bool(vm, entity && !entity->inactive);
            return 1;
        }
        case HF_POOL_REGISTER: {
            const char* name = argc >= 1 && host_is_string(a[0]) ? vm_value_string(vm, a[0]) : 0;
            push_number(vm, FIX16_FROM_INT(register_pool(name)));
            return 1;
        }
        case HF_POOL_ACQUIRE: {
            const char* name = argc >= 1 && host_is_string(a[0]) ? vm_value_string(vm, a[0]) : 0;
            int pool_index = find_pool(name);
            host_value value = {0};
            if (pool_index < 0 && name && name[0]) {
                register_pool(name);
                pool_index = find_pool(name);
            }
            if (pool_index >= 0) {
                ps1_runtime_pool* pool = &s_pools[pool_index];
                int i;
                for (i = 0; i < pool->count; ++i) {
                    const ps1_entity* entity = ps1_scene_entity(pool->indices[i]);
                    if (entity && entity->inactive) {
                        set_entity_active_recursive(pool->indices[i], 1, 1);
                        value.tag = HOST_VAL_HOST;
                        value.ref.kind = HOST_REF_ENTITY;
                        value.ref.entity_idx = pool->indices[i];
                        break;
                    }
                }
            }
            vm_push(vm, value);
            return 1;
        }
        case HF_POOL_RELEASE: {
            int index = argc >= 1 ? vm_entity_index(a[0]) : -1;
            if (index >= 0) set_entity_active_recursive((unsigned)index, 0, 1);
            push_bool(vm, index >= 0);
            return 1;
        }
        case HF_POOL_COUNT: {
            const char* name = argc >= 1 && host_is_string(a[0]) ? vm_value_string(vm, a[0]) : 0;
            int pool_index = find_pool(name);
            push_number(vm, FIX16_FROM_INT(pool_index >= 0 ? (int)s_pools[pool_index].count : 0));
            return 1;
        }
        case HF_SCENE_PREWARM: {
            const char* path = argc >= 1 && host_is_string(a[0]) ? vm_value_string(vm, a[0]) : 0;
            unsigned int i;
            for (i = 0; i < g_ps1_scene.prefab_count; ++i)
                if (path && g_ps1_scene.prefabs[i].path &&
                    !strcmp(g_ps1_scene.prefabs[i].path, path)) {
                    push_number(vm, FIX16_FROM_INT((int)g_ps1_scene.prefabs[i].count));
                    return 1;
                }
            push_number(vm, 0);
            return 1;
        }
        case HF_SCENE_SPAWN: {
            const char* path = argc >= 1 && host_is_string(a[0]) ? vm_value_string(vm, a[0]) : 0;
            host_value value = {0};
            unsigned int i;
            int j;
            for (i = 0; i < g_ps1_scene.prefab_count; ++i) {
                const ps1_prefab_entry* prefab = &g_ps1_scene.prefabs[i];
                if (!path || !prefab->path || strcmp(prefab->path, path)) continue;
                for (j = 0; j < (int)prefab->count; ++j) {
                    const ps1_entity* root = ps1_scene_entity(prefab->roots[j]);
                    ps1_entity* mutable_root;
                    if (!root || !root->inactive) continue;
                    set_entity_active_recursive(prefab->roots[j], 1, 1);
                    mutable_root = ps1_scene_mutable_entity(prefab->roots[j]);
                    if (mutable_root && argc >= 4) {
                        mutable_root->position[0] = (fix16_t)a[1].ival;
                        mutable_root->position[1] = (fix16_t)a[2].ival;
                        mutable_root->position[2] = (fix16_t)a[3].ival;
                        ps1_scene_resolve_hierarchy();
                    }
                    value.tag = HOST_VAL_HOST;
                    value.ref.kind = HOST_REF_ENTITY;
                    value.ref.entity_idx = prefab->roots[j];
                    break;
                }
                break;
            }
            vm_push(vm, value);
            return 1;
        }
        case HF_VEC3_CREATE:
            vm_push(vm,vm_make_vec3(argc>0?a[0].ival:0,argc>1?a[1].ival:0,argc>2?a[2].ival:0));return 1;
        case HF_VEC3_UP: vm_push(vm,vm_make_vec3(0,FIX16_ONE,0));return 1;
        case HF_VEC3_FORWARD: vm_push(vm,vm_make_vec3(0,0,-FIX16_ONE));return 1;
        case HF_VEC3_RIGHT: vm_push(vm,vm_make_vec3(FIX16_ONE,0,0));return 1;
        case HF_VEC3_ADD:
        case HF_VEC3_SUB:
        case HF_VEC3_SCALE:
        case HF_VEC3_LENGTH:
        case HF_VEC3_NORMALIZE:
        case HF_VEC3_DISTANCE: {
            fix16_t v[3]={0,0,0},w[3]={0,0,0},out[3]={0,0,0},length; unsigned int axis;
            if(argc<1||!vm_read_vec3(a[0],v)) { host_log("[VM] invalid Vector3 argument");push_nil(vm);return 0; }
            if(host_id==HF_VEC3_DISTANCE||host_id==HF_VEC3_ADD||host_id==HF_VEC3_SUB)
                if(argc<2||!vm_read_vec3(a[1],w)){host_log("[VM] invalid Vector3 argument");push_nil(vm);return 0;}
            if(host_id==HF_VEC3_LENGTH||host_id==HF_VEC3_NORMALIZE||host_id==HF_VEC3_DISTANCE) {
                length=vector_length((int64_t)v[0]-w[0],(int64_t)v[1]-w[1],(int64_t)v[2]-w[2]);
                if(host_id!=HF_VEC3_NORMALIZE){push_number(vm,length);return 1;}
                for(axis=0;axis<3;++axis)out[axis]=length?fix16_div(v[axis],length):0;
            } else for(axis=0;axis<3;++axis)
                out[axis]=host_id==HF_VEC3_SCALE?fix16_mul(v[axis],argc>1?a[1].ival:FIX16_ONE):
                    host_id==HF_VEC3_ADD?fix16_add(v[axis],w[axis]):fix16_sub(v[axis],w[axis]);
            vm_push(vm,vm_make_vec3(out[0],out[1],out[2]));return 1;
        }
        case HF_ENTITY_DESTROY: {
            if (argc == 1 && a[0].tag == HOST_VAL_HOST && a[0].ref.kind == HOST_REF_ENTITY)
                ps1_scene_request_destroy(a[0].ref.entity_idx);
            else if (argc == 1 && a[0].tag == HOST_VAL_NUMBER && a[0].ival > 0 &&
                     a[0].ival % FIX16_ONE == 0) {
                unsigned int i;
                uint32_t id = (uint32_t)(a[0].ival / FIX16_ONE);
                for (i = 0; i < ps1_scene_entity_count(); ++i) {
                    const ps1_entity* entity = ps1_scene_entity(i);
                    if (entity && entity->id == id) { ps1_scene_request_destroy(i); break; }
                }
            }
            push_nil(vm);
            return 1;
        }
        case HF_PHYSICS_OTHER_ENTITY_ID:
            push_number(vm, FIX16_FROM_INT((int32_t)s_other_entity_id));
            return 1;
        case HF_ENTITY_GETID: {
            const ps1_entity* entity = argc >= 1 && a[0].tag == HOST_VAL_HOST
                ? ps1_scene_entity(a[0].ref.entity_idx) : 0;
            push_number(vm, entity ? FIX16_FROM_INT((int32_t)entity->id) : 0);
            return 1;
        }
        case HF_ENTITY_GETNAME: {
            int index=argc?vm_entity_index(a[0]):-1; host_value result={0};
            const ps1_entity* e=index>=0?ps1_scene_entity((unsigned)index):0;
            if(e){result.tag=HOST_VAL_NATIVE_STRING;result.text=e->name;}vm_push(vm,result);return 1;
        }
        case HF_ANIMATOR_SETFLOAT:
        case HF_ANIMATOR_SETBOOL:
        case HF_ANIMATOR_SETINT:
        case HF_ANIMATOR_SETTRIGGER:
        case HF_ANIMATOR_SETTRIGGER_HELD:
        case HF_ANIMATOR_RELEASE_TRIGGER: {
            int trigger=host_id==HF_ANIMATOR_SETTRIGGER || host_id==HF_ANIMATOR_SETTRIGGER_HELD || host_id==HF_ANIMATOR_RELEASE_TRIGGER;
            int offset=argc>=(trigger?2:3)?1:0;
            int target=offset?vm_entity_index(a[0]):vm_instance_entity_index(vm);
            const char* name=argc>offset && host_is_string(a[offset])?vm_value_string(vm,a[offset]):0;
            if(target>=0 && name) {
                if(host_id==HF_ANIMATOR_SETTRIGGER)ps1_scene_set_animator_trigger((unsigned)target,name);
                else if(host_id==HF_ANIMATOR_SETTRIGGER_HELD)ps1_scene_set_animator_trigger_held((unsigned)target,name);
                else if(host_id==HF_ANIMATOR_RELEASE_TRIGGER)ps1_scene_release_animator_trigger((unsigned)target,name);
                else if(argc>offset+1)ps1_scene_set_animator_float((unsigned)target,name,a[offset+1].tag==HOST_VAL_BOOL?(a[offset+1].ival?FIX16_ONE:0):a[offset+1].ival);
            }
            push_nil(vm);return 1;
        }
        case HF_ANIMATOR_NORMALIZED_TIME: {
            unsigned entity=(unsigned)vm_instance_entity_index(vm);int offset=0;
            if(argc && a[0].tag==HOST_VAL_HOST){entity=a[0].ref.entity_idx;offset=1;}
            const char* name=argc>offset && host_is_string(a[offset]) ? vm_value_string(vm,a[offset]):0;
            push_number(vm,ps1_scene_animator_normalized_time(entity,name));return 1;
        }
        case HF_AUDIO_PLAY:
        case HF_AUDIO_STOP:
        case HF_AUDIO_PAUSE:
        case HF_AUDIO_UNPAUSE: {
            unsigned int entity_index = (unsigned int)vm_instance_entity_index(vm);
            if (argc >= 1) {
                if (a[0].tag == HOST_VAL_HOST && a[0].ref.kind == HOST_REF_AUDIO_SOURCE) entity_index = a[0].ref.entity_idx;
                else if (a[0].tag == HOST_VAL_NUMBER && a[0].ival >= FIX16_ONE) entity_index = (unsigned)(a[0].ival/FIX16_ONE)-1u;
                else {push_bool(vm,0);return 1;}
            }
            if (entity_index >= ps1_scene_entity_count()) {push_bool(vm,0);return 1;}
            if (host_id == HF_AUDIO_PLAY) push_bool(vm, ps1_audio_play(entity_index));
            else if (host_id == HF_AUDIO_STOP) { ps1_audio_stop(entity_index); push_bool(vm, 1); }
            else if (host_id == HF_AUDIO_PAUSE) { ps1_audio_pause(entity_index); push_bool(vm, 1); }
            else { ps1_audio_unpause(entity_index); push_bool(vm, 1); }
            return 1;
        }
        case HF_AUDIO_SET_CLIP:
        case HF_AUDIO_SET_VOLUME:
        case HF_AUDIO_SET_LOOP:
        case HF_AUDIO_SET_MUTE:
        case HF_AUDIO_SET_AWAKE:
        case HF_AUDIO_SET_ENABLED: {
            unsigned int entity_index=0;
            if (argc >= 2 && a[0].tag == HOST_VAL_HOST && a[0].ref.kind == HOST_REF_AUDIO_SOURCE) entity_index=a[0].ref.entity_idx;
            else if (argc >= 2 && a[0].tag == HOST_VAL_NUMBER && a[0].ival>=FIX16_ONE) entity_index=(unsigned)(a[0].ival/FIX16_ONE)-1u;
            else {
                push_bool(vm, 0);
                return 1;
            }
            ps1_entity* entity = ps1_scene_mutable_entity(entity_index);
            if (!entity) { push_bool(vm, 0); return 1; }
            if (host_id == HF_AUDIO_SET_CLIP) {
                int index=host_is_string(a[1])?ps1_audio_find_clip(vm_value_string(vm,a[1])):a[1].ival/FIX16_ONE;
                if(index<0||index>(int)g_ps1_audio_clip_count){host_log("Audio clip is not in build assets");push_bool(vm,0);return 1;}
                ps1_audio_stop(entity_index);
                entity->audio_clip_index=(uint8_t)index;
            } else if (host_id == HF_AUDIO_SET_VOLUME) {
                fix16_t value = (fix16_t)a[1].ival;
                if (value < 0) value = 0;
                if (value > FIX16_ONE) value = FIX16_ONE;
                entity->audio_volume_q8 = (uint8_t)(((int64_t)value * 255) / FIX16_ONE);
                ps1_audio_apply_entity(entity_index);
            } else if (host_id == HF_AUDIO_SET_LOOP) {
                entity->audio_loop = a[1].ival != 0;
            } else if (host_id == HF_AUDIO_SET_MUTE) {
                entity->audio_mute = a[1].ival != 0;
                ps1_audio_apply_entity(entity_index);
            } else if (host_id == HF_AUDIO_SET_AWAKE) {
                entity->audio_play_on_awake = a[1].ival != 0;
            } else if (host_id == HF_AUDIO_SET_ENABLED) {
                entity->audio_enabled = a[1].ival != 0;
                if (!entity->audio_enabled) ps1_audio_stop(entity_index);
            }
            push_bool(vm, 1);
            return 1;
        }
        case HF_CAMERA_RIGHTX: {
            fix16_t v = 0;
            active_camera_planar_axes(&v, 0, 0, 0, 0);
            push_number(vm, v);
            return 1;
        }
        case HF_CAMERA_RIGHTZ: {
            fix16_t v = 0;
            active_camera_planar_axes(0, &v, 0, 0, 0);
            push_number(vm, v);
            return 1;
        }
        case HF_CAMERA_FORWARDX: {
            fix16_t v = 0;
            active_camera_planar_axes(0, 0, &v, 0, 0);
            push_number(vm, v);
            return 1;
        }
        case HF_CAMERA_FORWARDZ: {
            fix16_t v = 0;
            active_camera_planar_axes(0, 0, 0, &v, 0);
            push_number(vm, v);
            return 1;
        }
        case HF_CAMERA_YAW: {
            fix16_t v = 0;
            active_camera_planar_axes(0, 0, 0, 0, &v);
            push_number(vm, v);
            return 1;
        }
        case HF_CAMERA_ROTATEPITCH: {
            const int handle = argc >= 1 ? (int)((fix16_t)a[0].ival / FIX16_ONE) : 0;
            const int index = handle == 0 ? vm_instance_entity_index(vm) : handle - 1;
            ps1_entity* camera = index >= 0 ? ps1_scene_mutable_entity((unsigned int)index) : 0;
            const ps1_entity* parent = camera && camera->parent_entity_index >= 0 ?
                ps1_scene_entity((unsigned int)camera->parent_entity_index) : 0;
            fix16_t parent_pitch = parent ? parent->rotation[0] : 0;
            fix16_t minimum, maximum, pitch;
            if (argc < 4 || !camera || !camera->has_camera) { push_number(vm, 0); return 1; }
            minimum = (fix16_t)a[2].ival; maximum = (fix16_t)a[3].ival;
            if (minimum > maximum) { fix16_t swap = minimum; minimum = maximum; maximum = swap; }
            pitch = fix16_add(fix16_sub(camera->rotation[0], parent_pitch), (fix16_t)a[1].ival);
            if (pitch < minimum) pitch = minimum;
            if (pitch > maximum) pitch = maximum;
            /* Runtime transforms are flattened world values. Keep the parent
             * contribution while clamping the camera's own local pitch. */
            camera->rotation[0] = fix16_add(parent_pitch, pitch);
            push_number(vm, pitch);
            return 1;
        }
        case HF_CAMERA_FOLLOW: {
            /* Camera.Follow(cameraHandle, controllerYaw, distance, height,
             *               lookHeight, sharpness[, pitchOffset]). Entity-reference fields
             * are exported as one-based scene indices so zero remains None. */
            const fix16_t radians_to_degrees = (fix16_t)3754936;
            const int camera_handle = argc >= 1 ?
                (int)((fix16_t)a[0].ival / FIX16_ONE) : 0;
            const int camera_index = camera_handle - 1;
            const int target_index = vm_instance_entity_index(vm);
            ps1_entity* camera;
            ps1_entity* target;
            fix16_t yaw;
            fix16_t distance;
            fix16_t height;
            fix16_t look_height;
            fix16_t sharpness;
            fix16_t pitch;
            fix16_t turn;
            fix16_t pitch_turn;
            fix16_t sy;
            fix16_t cy;
            fix16_t sp;
            fix16_t cp;
            fix16_t horizontal_distance;
            fix16_t desired[3];
            fix16_t follow_position[3];
            fix16_t look_pivot[3];
            fix16_t alpha;
            fix16_t direction[3];
            fix16_t horizontal;

            if (camera_index < 0 || target_index < 0) {
                push_bool(vm, 0);
                return 1;
            }
            camera = ps1_scene_mutable_entity((unsigned int)camera_index);
            target = ps1_scene_mutable_entity((unsigned int)target_index);
            if (!camera || !target || !camera->has_camera) {
                push_bool(vm, 0);
                return 1;
            }

            yaw = argc >= 2 ? (fix16_t)a[1].ival : 0;
            distance = argc >= 3 ? (fix16_t)a[2].ival : 0;
            height = argc >= 4 ? (fix16_t)a[3].ival : 0;
            look_height = argc >= 5 ? (fix16_t)a[4].ival : 0;
            sharpness = argc >= 6 ? (fix16_t)a[5].ival : 0;
            pitch = argc >= 7 ? (fix16_t)a[6].ival : 0;
            if (distance < 0) distance = 0;
            if (sharpness < 0) sharpness = 0;

            turn = fix16_div(yaw, FIX16_FROM_INT(360));
            pitch_turn = fix16_div(pitch, FIX16_FROM_INT(360));
            sy = fix16_sin(turn);
            cy = fix16_cos(turn);
            sp = fix16_sin(pitch_turn);
            cp = fix16_cos(pitch_turn);
            horizontal_distance = fix16_mul(cp, distance);
            desired[0] = fix16_add(
                target->position[0], fix16_mul(sy, horizontal_distance));
            desired[1] = fix16_sub(
                fix16_add(target->position[1], height), fix16_mul(sp, distance));
            desired[2] = fix16_add(
                target->position[2], fix16_mul(cy, horizontal_distance));
            alpha = sharpness <= 0
                ? FIX16_ONE
                : fix16_clamp(fix16_mul(sharpness, s_delta_q16_16), 0, FIX16_ONE);
            for (int axis = 0; axis < 3; ++axis) {
                follow_position[axis] = fix16_add(
                    camera->position[axis],
                    fix16_mul(fix16_sub(desired[axis], camera->position[axis]), alpha));
            }
            look_pivot[0] = target->position[0];
            look_pivot[1] = fix16_add(target->position[1], look_height);
            look_pivot[2] = target->position[2];
            ps1_physics_camera_sweep(
                (unsigned int)target_index, (unsigned int)camera_index,
                look_pivot, follow_position, FIX16_ONE / 6, camera->position);

            direction[0] = fix16_sub(target->position[0], camera->position[0]);
            direction[1] = fix16_sub(
                fix16_add(target->position[1], look_height), camera->position[1]);
            direction[2] = fix16_sub(target->position[2], camera->position[2]);
            horizontal = fix16_sqrt(fix16_add(
                fix16_mul(direction[0], direction[0]),
                fix16_mul(direction[2], direction[2])));
            camera->rotation[0] = fix16_mul(
                host_atan2(direction[1], horizontal), radians_to_degrees);
            camera->rotation[1] = fix16_mul(
                host_atan2(fix16_neg(direction[0]), fix16_neg(direction[2])),
                radians_to_degrees);
            camera->rotation[2] = 0;
            push_bool(vm, 1);
            return 1;
        }
        default: {
            /* Log unimplemented host calls only the first few times. */
            static uint32_t s_unimpl_count[64];
            uint32_t slot = host_id < 64 ? host_id : 0;
            if (s_unimpl_count[slot] < 3) {
                char tag[24]; int n = 0;
                const char* hd = "[VM] unimpl host #";
                while (hd[n]) { tag[n] = hd[n]; ++n; }
                n += fmt_uint_local(host_id, tag + n, (int)sizeof(tag) - n - 1);
                tag[n] = 0;
                host_log(tag);
                ++s_unimpl_count[slot];
            }
            push_nil(vm);
            return 1;
        }
    }
}
