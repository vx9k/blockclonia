#version 450

precision highp float;
precision highp int;

// Blurred and double vision: the world frame, defocused, seen twice side by
// side when the eyes stop tracking together. Bloom (bloom.frag's blurred
// glow) is added on top. Then what a failing or drowsy brain takes away:
// colour (grey-out), the edges of the view (tunnel vision) and light, and
// while passing out an uneven dark that breathes with the last heartbeats,
// with the smeared colours a starved brain dreams in.
layout(set = 0, binding = 0) uniform mediump sampler2D u_scene;
layout(set = 0, binding = 1) uniform mediump sampler2D u_bloom;

layout(push_constant) uniform PostPush {
    vec2 texel;   // 1 / framebuffer size
    float radius; // defocus radius, pixels
    float ghost;  // distance between the two images, pixels
    float bloom;  // how much of the glow is added (0: none)
    float grey;   // 0..1 colour lost
    float tunnel; // 0..1 the view closed in from the edges
    float dim;    // 0..1 light lost
    float ragged; // 0..1 the uneven dark of passing out closed in
    float beat;   // 0..1 where the heartbeat is: the dark widens on each beat
    float dream;  // 0..1 dream fragments
    float time;   // s
} pc;

layout(location = 0) in vec2 f_uv;

layout(location = 0) out vec4 o_color;

// Nine bilinear taps: the centre, then a ring alternating between the full
// and half radius, so a wide radius reads as a soft disc rather than eight
// copies. Weak GPUs only pay for it while the player is concussed.
vec3 defocus(vec2 uv)
{
    vec2 r = pc.texel * pc.radius;
    vec3 c = texture(u_scene, uv).rgb * 0.2;
    c += texture(u_scene, uv + vec2(1.0, 0.0) * r).rgb * 0.1;
    c += texture(u_scene, uv + vec2(0.354, 0.354) * r).rgb * 0.1;
    c += texture(u_scene, uv + vec2(0.0, 1.0) * r).rgb * 0.1;
    c += texture(u_scene, uv + vec2(-0.354, 0.354) * r).rgb * 0.1;
    c += texture(u_scene, uv + vec2(-1.0, 0.0) * r).rgb * 0.1;
    c += texture(u_scene, uv + vec2(-0.354, -0.354) * r).rgb * 0.1;
    c += texture(u_scene, uv + vec2(0.0, -1.0) * r).rgb * 0.1;
    c += texture(u_scene, uv + vec2(0.354, -0.354) * r).rgb * 0.1;
    return c;
}

// Value noise, smooth and cheap: no texture, so it costs nothing to bind.
float hash(vec2 p)
{
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float noise(vec2 p)
{
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x),
               f.y);
}

void main()
{
    vec3 c = vec3(0.0);
    if (pc.radius > 0.0 || pc.ghost > 0.0) {
        vec2 g = vec2(0.5 * pc.ghost * pc.texel.x, 0.0);
        c = 0.5 * (defocus(f_uv - g) + defocus(f_uv + g));
    } else {
        c = texture(u_scene, f_uv).rgb;  // bloom alone: one fetch
    }
    if (pc.bloom > 0.0) c += texture(u_bloom, f_uv).rgb * pc.bloom;
    // Rec. 709 luma: grey keeps the brightness the eye sees.
    c = mix(c, vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), pc.grey);
    // The dark closes in round the centre: the clear disc shrinks from past
    // the corners to a pinhole, and its edge stays soft. The aspect keeps
    // it round on a wide screen.
    vec2 d = (f_uv - 0.5) * vec2(pc.texel.y / pc.texel.x, 1.0);
    float edge = mix(1.0, 0.04, pc.tunnel);
    c *= 1.0 - smoothstep(edge * 0.6, edge, length(d)) * min(1.0, pc.tunnel * 4.0);
    // Passing out: the dark's edge wanders. The noise is read on a circle
    // round the centre so it closes up seamlessly, drifts with time so no
    // two faints look alike, and the edge pulls in a little on each beat.
    if (pc.ragged > 0.0) {
        float a = atan(d.y, d.x + 1e-6); // atan(0, 0) is undefined at the centre pixel
        vec2 ring = vec2(cos(a), sin(a)) * 1.7 + vec2(pc.time * 0.11, pc.time * -0.07);
        float n = noise(ring) * 0.65 + noise(ring * 2.3 + 5.0) * 0.35;
        float reach = mix(0.95, 0.03, pc.ragged) * (0.7 + 0.6 * n) * (1.0 - 0.08 * pc.beat);
        c *= 1.0 - smoothstep(reach * 0.45, reach, length(d)) * min(1.0, pc.ragged * 3.0);
    }
    c *= 1.0 - pc.dim;
    // A starved brain's dreams: slow, smeared patches of a remembered sky
    // and ground, over the dark.
    if (pc.dream > 0.0) {
        // They come and go: a fragment every several seconds, not a picture.
        float come = smoothstep(0.55, 0.85, noise(vec2(pc.time * 0.18, 3.1)));
        vec2 q = f_uv * 3.5 + vec2(pc.time * 0.02, pc.time * -0.013);
        float m = noise(q + noise(q * 1.3 + pc.time * 0.05));
        vec3 dream = mix(vec3(0.18, 0.26, 0.45), vec3(0.42, 0.33, 0.2), smoothstep(0.35, 0.75, m + 0.3 * (f_uv.y - 0.5)));
        c += dream * smoothstep(0.62, 0.85, m) * pc.dream * come * 0.15;
    }
    o_color = vec4(c, 1.0);
}
