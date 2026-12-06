/* SPDX-License-Identifier: MIT */
/*
 * mipsync_glue.h - between the engine and generated script glue (internal).
 * Scripts never include this; the editor generates the code that does.
 */
#ifndef MIPSYNC_GLUE_H
#define MIPSYNC_GLUE_H

#include "mipsync.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What an event receives besides `self`. */
typedef struct MpCallArgs {
    float dt;        /* _update / _late_update */
    MpEntity other;  /* _on_collision_* / _on_trigger_* */
} MpCallArgs;

typedef void (*MpGlueEntry)(void* self, const MpCallArgs* args);

typedef struct MpGlueMethod {
    const char* name;   /* component method name, e.g. "OnTriggerEnter" */
    MpGlueEntry entry;
} MpGlueMethod;

/* Inspector values cross as one number (float/int/bool/entity, vec3 as
 * three) or one text (asset paths) per component field. */
typedef struct MpGlueModule {
    const char* name;
    uint32_t size;
    uint32_t align;
    const char* layout;  /* every member "name:type;" - unchanged layout keeps state on reload */
    void (*init)(void* self, const double* numbers, const char* const* texts);
    void (*apply)(void* self, const double* numbers, const char* const* texts);
    void (*read)(const void* self, double* numbers);
    uint32_t method_count;
    const MpGlueMethod* methods;
} MpGlueModule;

/* PS1: the component structs live in a fixed pool per script. */
typedef struct MpPs1Module {
    uint32_t size;
    uint16_t capacity;
    void* pool;
    uint16_t* used;
    void (*init)(void* self, const int32_t* q16_numbers, const char* const* texts);
    uint32_t method_count;
    const MpGlueMethod* methods;
} MpPs1Module;

#define MIPSYNC_GLUE_VERSION 1
#ifndef MIPSYNC_PS1
/* Exported by the desktop script library. */
typedef const MpGlueModule* const* (*MpGlueRegisterFn)(const MpHostApi* api, uint32_t* count,
                                                       uint32_t* glue_version);
#define MIPSYNC_GLUE_REGISTER "mipsync_register_scripts"
#endif

#ifdef __cplusplus
}
#endif
#endif
