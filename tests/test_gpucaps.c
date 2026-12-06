/* Choosing Vulkan features from what the GPU offers (gpucaps.c). */
#include "gpucaps.h"
#include "mem.h"
#include "paths.h"
#include "save.h"
#include "test_util.h"

#include <stdio.h>
#include <string.h>

/* A 1.4 desktop device offering everything the renderer can use. */
static gpu_offer full_offer(void)
{
    gpu_offer o = {0};
    memset(&o, 0, sizeof o);
    o.instance_api = GPU_API(1, 4);
    o.device_api = GPU_API(1, 4) | 363u; /* patch bits, as drivers report */
    o.multi_draw_indirect = o.draw_indirect_first_instance = 1;
    o.max_draw_indirect_count = UINT32_MAX;
    o.sampler_anisotropy = 1;
    o.max_sampler_anisotropy = 16.0f;
    o.timestamp_compute_and_graphics = 1;
    o.timestamp_valid_bits = 36;
    o.timestamp_period = 52.08f;
    o.timeline_semaphore = o.host_query_reset = 1;
    o.dynamic_rendering = o.synchronization2 = 1;
    o.khr_dynamic_rendering = o.khr_synchronization2 = 1;
    o.host_image_copy = 1;
    o.ext_memory_budget = 1;
    o.present_relaxed = 1;
    o.pipeline_cache = 1;
    o.light_4bit = 1;
    o.shadow_depth = 1;
    return o;
}

static void test_versions(void)
{
    /* The minimum of loader, headers, 1.4 and the cap; patch dropped. */
    CHECK(gpucaps_instance_api(GPU_API(1, 4) | 309u, GPU_API(1, 4) | 357u, 0) == GPU_API(1, 4));
    CHECK(gpucaps_instance_api(GPU_API(1, 4), GPU_API(1, 3) | 239u, 0) == GPU_API(1, 3)); /* bookworm headers */
    CHECK(gpucaps_instance_api(GPU_API(1, 2), GPU_API(1, 4), 0) == GPU_API(1, 2));        /* old loader */
    CHECK(gpucaps_instance_api(GPU_API(1, 5), GPU_API(1, 5), 0) == GPU_API_MAX);          /* newer than we know */
    CHECK(gpucaps_instance_api(GPU_API(1, 4), GPU_API(1, 4), GPU_API(1, 1)) == GPU_API(1, 1));
    CHECK(gpucaps_instance_api(GPU_API(1, 2), GPU_API(1, 4), GPU_API(1, 3)) == GPU_API(1, 2)); /* cap only lowers */
    CHECK(gpucaps_instance_api(0, GPU_API(1, 4), 0) == GPU_API(1, 0)); /* never below 1.0 */
    /* Device: min(device, instance). */
    CHECK(gpucaps_device_api(GPU_API(1, 4) | 363u, GPU_API(1, 2)) == GPU_API(1, 2));
    CHECK(gpucaps_device_api(GPU_API(1, 2) | 255u, GPU_API(1, 4)) == GPU_API(1, 2));
    /* The floor is 1.0: old drivers and loaders run too. */
    CHECK(GPU_API_MIN == GPU_API(1, 0));
    CHECK(gpucaps_usable(GPU_API(1, 4) | 363u, GPU_API(1, 3) | 275u));
    CHECK(gpucaps_usable(GPU_API(1, 1) | 128u, GPU_API(1, 4))); /* an old driver */
    CHECK(gpucaps_usable(GPU_API(1, 4), GPU_API(1, 1) | 121u)); /* an old loader */
    CHECK(gpucaps_usable(GPU_API(1, 4), gpucaps_instance_api(0, GPU_API(1, 4), 0))); /* a 1.0 loader */
    CHECK(gpucaps_usable(GPU_API(1, 0) | 68u, GPU_API(1, 0))); /* Android 2021 */

    /* A cap above the device is clamped to it, and said so. */
    CHECK(gpucaps_cap_clamped(GPU_API(1, 4), GPU_API(1, 3) | 275u));
    CHECK(!gpucaps_cap_clamped(GPU_API(1, 3), GPU_API(1, 3) | 275u));
    CHECK(!gpucaps_cap_clamped(GPU_API(1, 1), GPU_API(1, 4)) && !gpucaps_cap_clamped(0, GPU_API(1, 0)));

    /* Format transfer bits: reported from 1.1 or with maintenance1, implied
     * on a bare 1.0 driver. */
    CHECK(gpucaps_transfer_bits(GPU_API(1, 1), 0) && gpucaps_transfer_bits(GPU_API(1, 4) | 363u, 0));
    CHECK(gpucaps_transfer_bits(GPU_API(1, 0), 1) && !gpucaps_transfer_bits(GPU_API(1, 0) | 68u, 0));
    CHECK(GPU_API_MAJOR(GPU_API(1, 3) | 275u) == 1 && GPU_API_MINOR(GPU_API(1, 3) | 275u) == 3);
}

/* The renderer's sequence: instance from the loader, the headers and
 * HM_VK_API, then the device's offer, here one with no optional features.
 * Returns 0 where the renderer would refuse the device. */
static uint32_t renderer_api(uint32_t loader, uint32_t headers, const char *env, uint32_t device, char *s, size_t n)
{
    uint32_t cap = 0;
    (void)gpucaps_parse_api(env, &cap);
    gpu_offer o = {0};
    memset(&o, 0, sizeof o);
    o.instance_api = gpucaps_instance_api(loader, headers, cap);
    o.device_api = device;
    if (!gpucaps_usable(device, o.instance_api)) return 0;
    gpu_choice c = {0};
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == 0 && c.instance_api == o.instance_api);
    gpucaps_summary(&c, s, n);
    return c.device_api;
}

static void test_renderer_versions(void)
{
    char s[64] = {0};
    uint32_t v14 = GPU_API(1, 4) | 357u, v13 = GPU_API(1, 3) | 275u, old = GPU_API(1, 3) | 239u;
    /* Loader and headers 1.4.357, Mesa 26 at 1.4.363. */
    CHECK(renderer_api(v14, v14, NULL, GPU_API(1, 4) | 363u, s, sizeof s) == GPU_API(1, 4));
    CHECK(strcmp(s, "Vulkan 1.4") == 0);
    CHECK(renderer_api(v13, v13, NULL, GPU_API(1, 4) | 363u, s, sizeof s) == GPU_API(1, 3)); /* Ubuntu 24.04 */
    CHECK(renderer_api(old, old, NULL, GPU_API(1, 2) | 255u, s, sizeof s) == GPU_API(1, 2)); /* a 1.2 driver */
    CHECK(strcmp(s, "Vulkan 1.2") == 0);
    CHECK(renderer_api(v14, v14, "1.2", GPU_API(1, 4), s, sizeof s) == GPU_API(1, 2));
    CHECK(strcmp(s, "Vulkan 1.2") == 0);
    /* Run since the 1.0 floor: a 1.0 loader (no vkEnumerateInstanceVersion), a 1.1 driver. */
    CHECK(renderer_api(0, v14, NULL, GPU_API(1, 4), s, sizeof s) == GPU_API(1, 0));
    CHECK(strcmp(s, "Vulkan 1.0") == 0);
    CHECK(renderer_api(v14, v14, NULL, GPU_API(1, 1) | 128u, s, sizeof s) == GPU_API(1, 1));
    /* HM_VK_API caps down to 1.0; malformed, it caps nothing. */
    CHECK(renderer_api(v14, v14, "1.0", GPU_API(1, 4), s, sizeof s) == GPU_API(1, 0));
    CHECK(renderer_api(v14, v14, "1.1", GPU_API(1, 4), s, sizeof s) == GPU_API(1, 1));
    CHECK(renderer_api(v14, v14, "1.5", GPU_API(1, 4), s, sizeof s) == GPU_API(1, 4));
    CHECK(renderer_api(v14, v14, "", GPU_API(1, 4), s, sizeof s) == GPU_API(1, 4));
}

static void test_parse_api(void)
{
    uint32_t v = 7;
    CHECK(gpucaps_parse_api("1.2", &v) && v == GPU_API(1, 2));
    CHECK(gpucaps_parse_api(" 1.3 ", &v) && v == GPU_API(1, 3));
    CHECK(gpucaps_parse_api("1.4", &v) && v == GPU_API(1, 4));
    v = 7;
    CHECK(!gpucaps_parse_api("1.5", &v) && v == 7);
    CHECK(!gpucaps_parse_api("2.0", &v));
    CHECK(!gpucaps_parse_api("0.9", &v) && !gpucaps_parse_api("1.10", &v) && v == 7);
    CHECK(gpucaps_parse_api("1.0", &v) && v == GPU_API(1, 0));
    CHECK(gpucaps_parse_api("1.1", &v) && v == GPU_API(1, 1));
    v = 7;
    CHECK(!gpucaps_parse_api("1.", &v));
    CHECK(!gpucaps_parse_api("1.2x", &v));
    CHECK(!gpucaps_parse_api("", &v));
    CHECK(!gpucaps_parse_api(NULL, &v) && v == 7);
}

static void test_parse_disable(void)
{
    char unk[64] = {0};
    CHECK(gpucaps_parse_disable(NULL, unk, sizeof unk) == 0 && unk[0] == '\0');
    CHECK(gpucaps_parse_disable("", unk, sizeof unk) == 0);
    CHECK(gpucaps_parse_disable("mdi", unk, sizeof unk) == GPUCAP_MDI);
    CHECK(gpucaps_parse_disable(" MDI , DynRend,aniso ", unk, sizeof unk) ==
          (GPUCAP_MDI | GPUCAP_DYNREND | GPUCAP_ANISO));
    CHECK(unk[0] == '\0');
    CHECK(gpucaps_parse_disable("sync2,hostcopy,budget,timestamps,pcache", unk, sizeof unk) ==
          (GPUCAP_SYNC2 | GPUCAP_HOSTCOPY | GPUCAP_BUDGET | GPUCAP_TIMESTAMPS | GPUCAP_PCACHE));
    /* Switches again since the fence and command-buffer reset paths (#140). */
    CHECK(gpucaps_parse_disable("timeline,hostreset", unk, sizeof unk) == (GPUCAP_TIMELINE | GPUCAP_HOSTRESET));
    CHECK(unk[0] == '\0');
    CHECK(strcmp(gpucaps_name(GPUCAP_TIMELINE), "timeline") == 0 &&
          strcmp(gpucaps_name(GPUCAP_HOSTRESET), "hostreset") == 0);
    CHECK(gpucaps_parse_disable("all", unk, sizeof unk) == GPUCAP_ALL);
    CHECK(gpucaps_parse_disable("mdi,bogus,,warp", unk, sizeof unk) == GPUCAP_MDI);
    CHECK(strcmp(unk, "bogus,warp") == 0);
    CHECK(gpucaps_parse_disable("bogus", NULL, 0) == 0); /* no buffer is fine */
    /* Every name round-trips. */
    int names = 0;
    for (int i = 0; i < GPUCAP_COUNT; i++) {
        const char *n = gpucaps_name(1u << i);
        names += n && gpucaps_parse_disable(n, NULL, 0) == (1u << i);
    }
    CHECK(names == GPUCAP_COUNT);
    CHECK(gpucaps_name(1u << GPUCAP_COUNT) == NULL);
}

static void test_choose_full(void)
{
    gpu_offer o = full_offer();
    gpu_choice c = {0};
    gpucaps_choose(&o, 0, &c);
    CHECK(c.device_api == GPU_API(1, 4));
    CHECK(c.enabled == GPUCAP_ALL);
    CHECK(c.disabled == 0);
    CHECK(!c.dynrend_khr && !c.sync2_khr); /* core on 1.3+ */
    CHECK(c.anisotropy == 8.0f);           /* 16x offered, 8x used */
    CHECK(c.max_draw_indirect_count == UINT32_MAX);
    CHECK(c.timestamp_mask == (1ull << 36) - 1u);
    CHECK(c.timestamp_ms_per_tick > 5.2e-5 && c.timestamp_ms_per_tick < 5.21e-5);

    o.timestamp_valid_bits = 64;
    gpucaps_choose(&o, 0, &c);
    CHECK(c.timestamp_mask == UINT64_MAX);
    o.max_sampler_anisotropy = 4.0f;
    gpucaps_choose(&o, 0, &c);
    CHECK(c.anisotropy == 4.0f);
}

/* Each version step turns on exactly the features that are core there. */
static void test_choose_versions(void)
{
    gpu_offer o = full_offer();
    gpu_choice c = {0};
    uint32_t always = GPUCAP_MDI | GPUCAP_ANISO | GPUCAP_TIMESTAMPS | GPUCAP_PCACHE | GPUCAP_RELAXED | GPUCAP_BUDGET |
                      GPUCAP_LIGHT4 | GPUCAP_SHADOW | GPUCAP_TIMELINE | GPUCAP_HOSTRESET;

    uint32_t base = GPUCAP_MDI | GPUCAP_ANISO | GPUCAP_TIMESTAMPS | GPUCAP_PCACHE | GPUCAP_RELAXED | GPUCAP_BUDGET |
                    GPUCAP_LIGHT4 | GPUCAP_SHADOW;

    /* 1.1: synchronization2 through its extension; dynamic rendering only
     * with its two dependencies listed, and the fence and command-buffer
     * reset paths unless timeline and host reset have their extensions. */
    o.instance_api = GPU_API(1, 1);
    gpucaps_choose(&o, 0, &c);
    CHECK(c.device_api == GPU_API(1, 1) && c.enabled == (base | GPUCAP_SYNC2) && c.sync2_khr && !c.props2_khr);
    o.khr_create_renderpass2 = o.khr_depth_stencil_resolve = 1;
    o.khr_timeline_semaphore = o.ext_host_query_reset = 1;
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == (always | GPUCAP_SYNC2 | GPUCAP_DYNREND));
    CHECK(c.dynrend_khr && c.dynrend_deps && c.timeline_khr && c.hostreset_ext);

    /* 1.0 with properties2: the same through extensions, never dynamic
     * rendering; a bare 1.0 instance gets only the 1.0 features, and no
     * budget, which is read through properties2. */
    o.instance_api = GPU_API(1, 0);
    o.khr_props2 = 1;
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == (always | GPUCAP_SYNC2) && c.props2_khr && c.timeline_khr && !c.dynrend_khr);
    o.khr_props2 = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == (base & ~GPUCAP_BUDGET) && !c.sync2_khr && !c.timeline_khr);

    /* 1.2: sync2 and dynamic rendering through the KHR extensions. */
    o.instance_api = GPU_API(1, 2);
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == (always | GPUCAP_SYNC2 | GPUCAP_DYNREND));
    CHECK(c.dynrend_khr && c.sync2_khr);
    o.khr_dynamic_rendering = o.khr_synchronization2 = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & (GPUCAP_SYNC2 | GPUCAP_DYNREND)) && !c.dynrend_khr && !c.sync2_khr);
    o.khr_dynamic_rendering = o.khr_synchronization2 = 1;

    o.instance_api = GPU_API(1, 3);
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == (GPUCAP_ALL & ~GPUCAP_HOSTCOPY));
    CHECK(!c.dynrend_khr && !c.sync2_khr);

    o.instance_api = GPU_API(1, 4);
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == GPUCAP_ALL);
}

/* A Vulkan 1.2 device with no optional features gets the plain path. */
static void test_choose_minimal(void)
{
    gpu_offer o = {0};
    memset(&o, 0, sizeof o);
    o.instance_api = GPU_API(1, 4);
    o.device_api = GPU_API(1, 2);
    o.timestamp_valid_bits = 64; /* but timestampComputeAndGraphics is false */
    o.timestamp_period = 1.0f;
    o.host_image_copy = o.dynamic_rendering = o.synchronization2 = 1; /* 1.3 and 1.4, and no KHR extensions */
    gpu_choice c = {0};
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == 0);
    CHECK(c.anisotropy == 1.0f);
    CHECK(c.max_draw_indirect_count == 1);
    CHECK(c.timestamp_mask == 0);
    char s[160] = {0};
    gpucaps_summary(&c, s, sizeof s);
    CHECK(strcmp(s, "Vulkan 1.2") == 0);
}

static void test_dependencies(void)
{
    gpu_offer o = full_offer();
    gpu_choice c = {0};
    /* The section origin rides on firstInstance: MDI without it is useless. */
    o.draw_indirect_first_instance = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_MDI) && c.max_draw_indirect_count == 1);
    o = full_offer();
    o.multi_draw_indirect = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_MDI));
    o = full_offer();
    o.max_draw_indirect_count = 1; /* the 1.0 minimum without the feature */
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_MDI));

    /* Dynamic rendering transitions images with barrier2. */
    o = full_offer();
    gpucaps_choose(&o, GPUCAP_SYNC2, &c);
    CHECK(!(c.enabled & (GPUCAP_SYNC2 | GPUCAP_DYNREND)));
    CHECK(c.disabled == GPUCAP_SYNC2);
    o.synchronization2 = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_DYNREND));
    /* ...but synchronization2 alone is still used. */
    o = full_offer();
    gpucaps_choose(&o, GPUCAP_DYNREND, &c);
    CHECK((c.enabled & GPUCAP_SYNC2) && !(c.enabled & GPUCAP_DYNREND));

    o = full_offer();
    o.timestamp_compute_and_graphics = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_TIMESTAMPS));
    o = full_offer();
    o.timestamp_valid_bits = 0; /* the queue cannot time */
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_TIMESTAMPS));

    /* Anisotropy of 1 is no anisotropy. */
    o = full_offer();
    o.max_sampler_anisotropy = 1.0f;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_ANISO) && c.anisotropy == 1.0f);

    /* No pipeline cache without a path; no budget without the extension. */
    o = full_offer();
    o.pipeline_cache = 0;
    o.ext_memory_budget = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & (GPUCAP_PCACHE | GPUCAP_BUDGET)));
}

/* MoltenVK: everything but host image copy, which crashed there. */
static void test_portability(void)
{
    gpu_offer o = full_offer();
    o.portability_subset = 1;
    o.mutable_comparison_samplers = 1;
    gpu_choice c = {0};
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled == (GPUCAP_ALL & ~GPUCAP_HOSTCOPY));
    gpucaps_choose(&o, GPUCAP_HOSTCOPY, &c); /* HM_VK_DISABLE=hostcopy: it was never on offer */
    CHECK(!(c.disabled & GPUCAP_HOSTCOPY));
    /* Without mutable comparison samplers the shadow sampler cannot be
     * written into its set: no sun shadows. Elsewhere the flag is not read. */
    o.mutable_comparison_samplers = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_SHADOW) && (c.enabled & GPUCAP_LIGHT4));
    o.portability_subset = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled & GPUCAP_SHADOW);
}

/* A portability driver whose features could not be asked (a 1.0 device
 * without properties2) may forbid mutable comparison samplers: no sun
 * shadows, rather than a spec violation (Android 2021 profile, #140). */
static void test_portability_unqueried(void)
{
    gpu_offer o = full_offer();
    o.instance_api = GPU_API(1, 4);
    o.device_api = GPU_API(1, 0) | 68u;
    o.portability_subset = 1;
    o.mutable_comparison_samplers = 0;
    gpu_choice c = {0};
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_SHADOW) && (c.enabled & GPUCAP_LIGHT4));
    /* Asked through properties2 and allowed: shadows again. */
    o.khr_props2 = 1;
    o.mutable_comparison_samplers = 1;
    gpucaps_choose(&o, 0, &c);
    CHECK(c.enabled & GPUCAP_SHADOW);
}

/* A 1.0 device under a newer instance is asked through properties2 (the
 * renderer enables it wherever listed): the core
 * vkGetPhysicalDeviceFeatures2 is not valid for a 1.0 device. */
static void test_props2_instance(void)
{
    gpu_offer o = full_offer();
    o.device_api = GPU_API(1, 0) | 68u; /* a 1.4 instance */
    o.khr_props2 = 1;
    gpu_query q = {0};
    gpucaps_query_plan(&o, &q);
    CHECK(q.features2 == GPU_QUERY_KHR);
    gpu_choice c = {0};
    gpucaps_choose(&o, 0, &c);
    CHECK(c.props2_khr && (c.enabled & GPUCAP_BUDGET));
}

/* Which feature structures may be chained, per version and extension. */
static void test_query_plan(void)
{
    gpu_offer o = full_offer();
    gpu_query q = {0};
    gpucaps_query_plan(&o, &q);
    CHECK(q.features2 == GPU_QUERY_CORE && q.v12 && q.v13 && q.v14);
    CHECK(!q.dynrend && !q.sync2 && !q.timeline && !q.hostreset && !q.portability); /* all core */
    o.portability_subset = 1;
    gpucaps_query_plan(&o, &q);
    CHECK(q.portability);

    /* 1.2: the 1.3 features through their KHR structures, where listed. */
    o = full_offer();
    o.device_api = GPU_API(1, 2) | 197u;
    o.khr_timeline_semaphore = o.ext_host_query_reset = 1;
    gpucaps_query_plan(&o, &q);
    CHECK(q.features2 == GPU_QUERY_CORE && q.v12 && !q.v13 && !q.v14);
    CHECK(q.dynrend && q.sync2 && !q.timeline && !q.hostreset);
    o.khr_dynamic_rendering = 0;
    gpucaps_query_plan(&o, &q);
    CHECK(!q.dynrend && q.sync2);

    /* 1.1: no Vulkan12Features; timeline and host reset through their
     * extensions; dynamic rendering only with both of its dependencies. */
    o = full_offer();
    o.device_api = GPU_API(1, 1);
    o.khr_timeline_semaphore = o.ext_host_query_reset = 1;
    gpucaps_query_plan(&o, &q);
    CHECK(q.features2 == GPU_QUERY_CORE && !q.v12 && !q.v13 && !q.v14);
    CHECK(q.timeline && q.hostreset && q.sync2 && !q.dynrend);
    o.khr_create_renderpass2 = 1;
    gpucaps_query_plan(&o, &q);
    CHECK(!q.dynrend);
    o.khr_depth_stencil_resolve = 1;
    gpucaps_query_plan(&o, &q);
    CHECK(q.dynrend);
    /* The device is 1.3, but a 1.1 instance makes it a 1.1 device. */
    o.device_api = GPU_API(1, 3);
    o.instance_api = GPU_API(1, 1);
    gpucaps_query_plan(&o, &q);
    CHECK(!q.v12 && !q.v13 && q.dynrend);

    /* 1.0: only through VK_KHR_get_physical_device_properties2, and never
     * dynamic rendering; without the extension, nothing past 1.0. */
    o.instance_api = GPU_API(1, 0);
    o.khr_props2 = 1;
    gpucaps_query_plan(&o, &q);
    CHECK(q.features2 == GPU_QUERY_KHR && !q.v12 && q.timeline && q.hostreset && q.sync2 && !q.dynrend);
    o.khr_props2 = 0;
    o.portability_subset = 1;
    gpucaps_query_plan(&o, &q);
    CHECK(q.features2 == GPU_QUERY_NONE && !q.timeline && !q.hostreset && !q.sync2 && !q.portability);
}

/* Timeline semaphores and host query reset: core from 1.2, each with a
 * 1.0 fallback, and host reset only for timestamps. */
static void test_timeline_hostreset(void)
{
    gpu_offer o = full_offer();
    o.device_api = GPU_API(1, 2);
    gpu_choice c = {0};
    gpucaps_choose(&o, 0, &c);
    CHECK((c.enabled & GPUCAP_TIMELINE) && (c.enabled & GPUCAP_HOSTRESET) && !c.timeline_khr && !c.hostreset_ext);
    /* A driver that reports 1.2 without the features gets the fallbacks. */
    o.timeline_semaphore = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_TIMELINE) && (c.enabled & GPUCAP_HOSTRESET));
    o.timeline_semaphore = 1;
    o.host_query_reset = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK((c.enabled & GPUCAP_TIMELINE) && !(c.enabled & GPUCAP_HOSTRESET));
    /* Nothing to reset without timestamps, whichever way it is off. */
    o.host_query_reset = 1;
    o.timestamp_valid_bits = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_TIMESTAMPS) && !(c.enabled & GPUCAP_HOSTRESET) && !(c.disabled & GPUCAP_HOSTRESET));
    o.timestamp_valid_bits = 36;
    gpucaps_choose(&o, GPUCAP_TIMESTAMPS, &c);
    CHECK(!(c.enabled & GPUCAP_HOSTRESET) && (c.enabled & GPUCAP_TIMELINE));
    /* HM_VK_DISABLE=timeline,hostreset: the fallbacks on a capable machine. */
    gpucaps_choose(&o, GPUCAP_TIMELINE | GPUCAP_HOSTRESET, &c);
    CHECK(!(c.enabled & (GPUCAP_TIMELINE | GPUCAP_HOSTRESET)) && (c.enabled & GPUCAP_TIMESTAMPS));
    CHECK(c.disabled == (GPUCAP_TIMELINE | GPUCAP_HOSTRESET));
    /* The summary names them. */
    char s[256] = {0};
    gpucaps_choose(&o, 0, &c);
    gpucaps_summary(&c, s, sizeof s);
    CHECK(strstr(s, ", timeline semaphores") && strstr(s, ", host query reset") && !strstr(s, "semaphores (KHR)"));
}

/* At 1.2 and newer nothing goes through the 1.0 and 1.1 extension paths. */
static void test_choose_core_names(void)
{
    gpu_offer o = full_offer();
    o.device_api = GPU_API(1, 2);
    gpu_choice c = {0};
    gpucaps_choose(&o, 0, &c);
    CHECK((c.enabled & GPUCAP_DYNREND) && c.dynrend_khr && !c.dynrend_deps && !c.props2_khr);
    CHECK(c.enabled & GPUCAP_BUDGET);
    o.device_api = GPU_API(1, 3);
    gpucaps_choose(&o, 0, &c);
    CHECK((c.enabled & GPUCAP_DYNREND) && !c.dynrend_khr && !c.sync2_khr && !c.dynrend_deps);
}

static void test_overrides(void)
{
    gpu_offer o = full_offer();
    gpu_choice c = {0};
    uint32_t off = gpucaps_parse_disable("mdi,dynrend,sync2,aniso,hostcopy,budget,timestamps,pcache,light4,shadow",
                                         NULL, 0);
    gpucaps_choose(&o, off, &c);
    CHECK(c.enabled == (GPUCAP_RELAXED | GPUCAP_TIMELINE)); /* host reset went with the timestamps */
    CHECK(c.disabled == off);
    gpucaps_choose(&o, GPUCAP_ALL, &c);
    CHECK(c.enabled == 0);
    /* Disabling something the device lacks is not reported as disabled. */
    o.host_image_copy = 0;
    gpucaps_choose(&o, GPUCAP_HOSTCOPY, &c);
    CHECK(!(c.disabled & GPUCAP_HOSTCOPY));
    /* Without the 4-bit format (MoltenVK on an Intel Mac) light falls back
     * to RGBA8; the rest is unaffected. */
    o = full_offer();
    o.light_4bit = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_LIGHT4) && (c.enabled & GPUCAP_MDI));
    CHECK(gpucaps_parse_disable("light4", NULL, 0) == GPUCAP_LIGHT4 &&
          strcmp(gpucaps_name(GPUCAP_LIGHT4), "light4") == 0);
    /* Without a filterable depth format there are no sun shadows; the
     * rest is unaffected. */
    o = full_offer();
    o.shadow_depth = 0;
    gpucaps_choose(&o, 0, &c);
    CHECK(!(c.enabled & GPUCAP_SHADOW) && (c.enabled & GPUCAP_LIGHT4));
    o.shadow_depth = 1;
    gpucaps_choose(&o, gpucaps_parse_disable("shadow", NULL, 0), &c);
    CHECK(!(c.enabled & GPUCAP_SHADOW) && (c.disabled & GPUCAP_SHADOW));
    CHECK(strcmp(gpucaps_name(GPUCAP_SHADOW), "shadow") == 0);
    char sum[256] = {0};
    gpucaps_choose(&o, 0, &c);
    gpucaps_summary(&c, sum, sizeof sum);
    CHECK(strstr(sum, "sun shadows") != NULL);
    /* HM_VK_API=1.2 as the renderer applies it: the KHR paths, no 1.4. */
    uint32_t cap = 0;
    CHECK(gpucaps_parse_api("1.2", &cap));
    o = full_offer();
    o.instance_api = gpucaps_instance_api(GPU_API(1, 4), GPU_API(1, 4), cap);
    gpucaps_choose(&o, 0, &c);
    CHECK(c.device_api == GPU_API(1, 2) && c.dynrend_khr && !(c.enabled & GPUCAP_HOSTCOPY));
}

static void test_summary(void)
{
    gpu_offer o = full_offer();
    o.present_relaxed = 0;
    gpu_choice c = {0};
    char s[256] = {0};
    gpucaps_choose(&o, 0, &c);
    gpucaps_summary(&c, s, sizeof s);
    CHECK(strcmp(s, "Vulkan 1.4: multi-draw indirect, dynamic rendering, synchronization2, pipeline cache, "
                    "8x anisotropic, host image copy, memory budget, GPU timestamps, 4-bit light, sun shadows, "
                    "timeline semaphores, host query reset") == 0);
    o.instance_api = GPU_API(1, 2);
    gpucaps_choose(&o, GPUCAP_MDI | GPUCAP_PCACHE | GPUCAP_LIGHT4 | GPUCAP_SHADOW, &c);
    gpucaps_summary(&c, s, sizeof s);
    CHECK(strcmp(s, "Vulkan 1.2: dynamic rendering (KHR), synchronization2 (KHR), 8x anisotropic, "
                    "memory budget, GPU timestamps, timeline semaphores, host query reset") == 0);
    /* Truncation keeps a terminated prefix. */
    char small[12] = {0};
    memset(small, 'x', sizeof small);
    gpucaps_summary(&c, small, sizeof small);
    CHECK(small[sizeof small - 1] == '\0' && strncmp(small, "Vulkan 1.2:", 11) == 0);
}

static void put_u32(uint8_t *p, uint32_t v) { memcpy(p, &v, sizeof v); }

static void test_pipeline_cache_header(void)
{
    uint8_t uuid[16] = {0}, other[16] = {0};
    for (int i = 0; i < 16; i++) {
        uuid[i] = (uint8_t)(i * 7 + 1);
        other[i] = uuid[i];
    }
    other[15] ^= 1u;
    uint8_t blob[64] = {0};
    memset(blob, 0xAB, sizeof blob);
    put_u32(blob, 32);
    put_u32(blob + 4, 1);
    put_u32(blob + 8, 0x8086);
    put_u32(blob + 12, 0x46d0);
    memcpy(blob + 16, uuid, 16);
    CHECK(gpucaps_pipeline_cache_ok(blob, sizeof blob, 1u << 20, 0x8086, 0x46d0, uuid));
    CHECK(gpucaps_pipeline_cache_ok(blob, 32, 1u << 20, 0x8086, 0x46d0, uuid)); /* header only */
    CHECK(!gpucaps_pipeline_cache_ok(blob, sizeof blob, 32, 0x8086, 0x46d0, uuid)); /* over the cap */
    CHECK(!gpucaps_pipeline_cache_ok(blob, 31, 1u << 20, 0x8086, 0x46d0, uuid));    /* torn */
    CHECK(!gpucaps_pipeline_cache_ok(NULL, 64, 1u << 20, 0x8086, 0x46d0, uuid));
    CHECK(!gpucaps_pipeline_cache_ok(blob, sizeof blob, 1u << 20, 0x10005, 0x46d0, uuid)); /* other vendor */
    CHECK(!gpucaps_pipeline_cache_ok(blob, sizeof blob, 1u << 20, 0x8086, 0x46d1, uuid));  /* other device */
    CHECK(!gpucaps_pipeline_cache_ok(blob, sizeof blob, 1u << 20, 0x8086, 0x46d0, other)); /* other driver */
    put_u32(blob + 4, 2);
    CHECK(!gpucaps_pipeline_cache_ok(blob, sizeof blob, 1u << 20, 0x8086, 0x46d0, uuid)); /* unknown version */
    put_u32(blob + 4, 1);
    put_u32(blob, 16);
    CHECK(!gpucaps_pipeline_cache_ok(blob, sizeof blob, 1u << 20, 0x8086, 0x46d0, uuid)); /* bad header size */
    put_u32(blob, 65);
    CHECK(!gpucaps_pipeline_cache_ok(blob, sizeof blob, 1u << 20, 0x8086, 0x46d0, uuid)); /* header past the end */
}

/* The cache file is untrusted: only a regular file whose header matches the
 * device and that fits the cap reaches the driver. */
static void test_pipeline_cache_load(void)
{
    char dir[256] = {0}, good[300] = {0}, other[300] = {0}, link[300] = {0}, sub[300] = {0};
    if (!tmp_dir_make(dir, sizeof dir, "hm_pcache_")) {
        CHECK(0);
        return;
    }
    snprintf(good, sizeof good, "%s/good", dir);
    snprintf(other, sizeof other, "%s/other", dir);
    snprintf(link, sizeof link, "%s/link", dir);
    snprintf(sub, sizeof sub, "%s/sub", dir);
    uint8_t uuid[16] = {0};
    for (int i = 0; i < 16; i++) uuid[i] = (uint8_t)(i + 3);
    uint8_t blob[100] = {0};
    memset(blob, 0x5A, sizeof blob);
    put_u32(blob, 32);
    put_u32(blob + 4, 1);
    put_u32(blob + 8, 0x8086);
    put_u32(blob + 12, 0x46d0);
    memcpy(blob + 16, uuid, 16);
    size_t n = 7;
    void *p = NULL;

    CHECK(gpucaps_pipeline_cache_load(good, 4096, 0x8086, 0x46d0, uuid, &n) == NULL && n == 0); /* missing */
    CHECK(save_write_file(good, blob, sizeof blob) == 0);
    p = gpucaps_pipeline_cache_load(good, 4096, 0x8086, 0x46d0, uuid, &n);
    CHECK(p && n == sizeof blob && memcmp(p, blob, n) == 0);
    mem_free(p);
    CHECK(gpucaps_pipeline_cache_load(good, 99, 0x8086, 0x46d0, uuid, &n) == NULL && n == 0); /* over the cap */
    CHECK(gpucaps_pipeline_cache_load(good, 4096, 0x1002, 0x46d0, uuid, &n) == NULL); /* other GPU */
    CHECK(save_write_file(other, blob, 20) == 0); /* torn header */
    CHECK(gpucaps_pipeline_cache_load(other, 4096, 0x8086, 0x46d0, uuid, &n) == NULL);
    CHECK(save_write_file(other, "garbage", 7) == 0);
    CHECK(gpucaps_pipeline_cache_load(other, 4096, 0x8086, 0x46d0, uuid, &n) == NULL);
    if (tmp_symlink(good, link)) /* never followed */
        CHECK(gpucaps_pipeline_cache_load(link, 4096, 0x8086, 0x46d0, uuid, &n) == NULL);
    CHECK(paths_make_dirs(sub) == 0); /* not a regular file */
    CHECK(gpucaps_pipeline_cache_load(sub, 4096, 0x8086, 0x46d0, uuid, &n) == NULL);

    tmp_remove(sub);
    tmp_remove(link);
    tmp_remove(other);
    tmp_remove(good);
    tmp_remove(dir);
}

void test_gpucaps_all(void)
{
    test_versions();
    test_renderer_versions();
    test_parse_api();
    test_parse_disable();
    test_choose_full();
    test_choose_versions();
    test_choose_minimal();
    test_dependencies();
    test_portability();
    test_query_plan();
    test_portability_unqueried();
    test_props2_instance();
    test_choose_core_names();
    test_timeline_hostreset();
    test_overrides();
    test_summary();
    test_pipeline_cache_header();
    test_pipeline_cache_load();
}
