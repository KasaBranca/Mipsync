/* SPDX-License-Identifier: MIT */
#ifndef MIPSYNC_C_SCRIPTS_H
#define MIPSYNC_C_SCRIPTS_H
/* C script components (runtime/mipsync_c.c). */
#include "vm.h"
#include "scene.h"

/* Before binding a scene: frees every pooled component struct. */
void mipsync_c_reset(void);
/* After `inst->module` is set: gives a C script its struct, filled from the
 * Inspector values in `binding`. No effect for Mips# scripts. */
void mipsync_c_bind(script_instance* inst, const ps1_script_binding* binding);
/* Runs method `method` (index into the script's events) on `inst`. */
int mipsync_c_invoke(vm_state* vm, script_instance* inst, int method);
#endif
