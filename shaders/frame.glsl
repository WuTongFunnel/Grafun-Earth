// 128 bytes, shared with the C++ push constants.
layout(push_constant) uniform Frame {
    vec4 eye;      // xyz km, tan(vertical fov / 2)
    vec4 forward;
    vec4 right;    // w galaxy intensity
    vec4 up;       // w oxygen emission intensity
    vec4 sun;      // w GGX alpha
    ivec4 quality; // path limit, sphere samples, real-time steps, solar disk
    uvec4 pass;    // previous samples, row offset, reserved
    vec4 display;  // sky quaternion during tracing, then EV, knee, per-channel, reserved
} pc;
layout(binding=0, rgba32f) uniform image2D hdrImage;
layout(binding=1, rgba8) uniform writeonly image2D displayImage;
layout(local_size_x=8,local_size_y=8) in;
