/* SPDX-License-Identifier: MIT */
/* First-person controller: the C version of the built-in FirstPersonController.
 * Left stick / D-pad moves, right stick (or L1/R1, Triangle/Circle) looks,
 * Cross jumps. Attach it to an object with a Character Controller; put the
 * camera on a child object and drag it into View Camera. */
#include <mipsync.h>

typedef struct {
    MP_HEADER("Movement")
    float move_speed MP_MIN(0) MP_TOOLTIP("Movement speed in world units per second.");

    MP_HEADER("Look")
    MpEntity view_camera MP_TOOLTIP("Child camera used for vertical look. Leave None for a camera on this object.");
    float look_speed MP_MIN(0) MP_TOOLTIP("Degrees per second at full stick.");
    float min_pitch MP_RANGE(-89, 89) MP_TOOLTIP("Lowest vertical look angle in degrees.");
    float max_pitch MP_RANGE(-89, 89) MP_TOOLTIP("Highest vertical look angle in degrees.");

    MP_HEADER("Jump and Gravity")
    float jump_speed MP_MIN(0) MP_TOOLTIP("Initial upward speed in world units per second.");
    float gravity MP_MIN(0) MP_TOOLTIP("Downward acceleration in world units per second squared.");

    MP_HEADER("Runtime")
    float vertical_speed MP_READONLY MP_ORDER(1000);
    float view_pitch MP_READONLY MP_ORDER(1000);
} FirstPersonController;

MP_DEFAULTS(FirstPersonController) = {
    .move_speed = 5.0f,
    .look_speed = 144.0f,
    .min_pitch = -85.0f,
    .max_pitch = 85.0f,
    .jump_speed = 6.0f,
    .gravity = 18.0f,
};

void FirstPersonController_start(FirstPersonController* self) {
    (void)self;
    mp_use_character_controller();
    mp_set_cursor_locked(true);
}

void FirstPersonController_update(FirstPersonController* self, float dt) {
    MpEntity me = mp_self();

    /* The body turns around Y; the child camera handles vertical look. */
    float look_x = mp_axis("RightStickX");
    float look_y = mp_axis("RightStickY");
    if (mp_button("L1")) look_x -= 1.0f;   /* digital pads */
    if (mp_button("R1")) look_x += 1.0f;
    if (mp_button("Triangle")) look_y += 1.0f;
    if (mp_button("Circle")) look_y -= 1.0f;
    float look_length = mp_sqrt(look_x * look_x + look_y * look_y);
    if (look_length > 1.0f) {
        look_x /= look_length;
        look_y /= look_length;
    }
    MpVec3 rotation = mp_rotation(me);
    rotation.y -= look_x * self->look_speed * dt;
    mp_set_rotation(me, rotation);
    self->view_pitch = mp_camera_rotate_pitch(self->view_camera, look_y * self->look_speed * dt,
                                              self->min_pitch, self->max_pitch);

    /* Forward / right from the current yaw (Y up, -Z forward). */
    float yaw = rotation.y * 0.01745329f;
    float s = mp_sin(yaw), c = mp_cos(yaw);
    float move_x = mp_axis("LeftStickX");
    float move_y = mp_axis("LeftStickY");
    float dx = -s * move_y + c * move_x;
    float dz = -c * move_y - s * move_x;
    float length = mp_sqrt(dx * dx + dz * dz);
    if (length > 1.0f) {
        dx /= length;
        dz /= length;
    }

    /* Gravity in the air, a jump impulse on the ground. */
    if (mp_is_grounded()) {
        if (mp_button_down("Cross"))
            self->vertical_speed = self->jump_speed;
        else if (self->vertical_speed < 0.0f)
            self->vertical_speed = 0.0f;
    } else {
        self->vertical_speed -= self->gravity * dt;
    }

    /* Desired velocity; the character controller slides along walls and slopes. */
    mp_move(mp_vec3(dx * self->move_speed, self->vertical_speed, dz * self->move_speed));
}
