#include "gpucaps.h"
#include "mem.h"
#include "save.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* Largest anisotropy the filtered sampler asks for. 8x removes the smear on
 * ground seen at grazing angles to the render distance; 16x costs extra
 * texture fetches on weak GPUs for a difference hard to see on 16 px
 * textures. */
#define ANISO_MAX 8.0f

static const struct {
    uint32_t bit;
    const char *name;
} NAMES[GPUCAP_COUNT] = {
    {GPUCAP_MDI, "mdi"},
    {GPUCAP_DYNREND, "dynrend"},
    {GPUCAP_SYNC2, "sync2"},
    {GPUCAP_ANISO, "aniso"},
    {GPUCAP_HOSTCOPY, "hostcopy"},
    {GPUCAP_BUDGET, "budget"},
    {GPUCAP_TIMESTAMPS, "timestamps"},
    {GPUCAP_PCACHE, "pcache"},
    {GPUCAP_RELAXED, "relaxed"},
    {GPUCAP_LIGHT4, "light4"},
    {GPUCAP_SHADOW, "shadow"},
    {GPUCAP_TIMELINE, "timeline"},
    {GPUCAP_HOSTRESET, "hostreset"},
};

static uint32_t strip_patch(uint32_t v) { return GPU_API(GPU_API_MAJOR(v), GPU_API_MINOR(v)); }

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

uint32_t gpucaps_instance_api(uint32_t loader, uint32_t headers, uint32_t cap)
{
    uint32_t v = min_u32(strip_patch(loader), strip_patch(headers));
    v = min_u32(v, GPU_API_MAX);
    if (cap) v = min_u32(v, strip_patch(cap));
    return v < GPU_API(1, 0) ? GPU_API(1, 0) : v;
}

uint32_t gpucaps_device_api(uint32_t device, uint32_t instance)
{
    uint32_t v = min_u32(strip_patch(device), strip_patch(instance));
    return v < GPU_API(1, 0) ? GPU_API(1, 0) : v;
}

int gpucaps_usable(uint32_t device, uint32_t instance) { return gpucaps_device_api(device, instance) >= GPU_API_MIN; }

int gpucaps_parse_api(const char *s, uint32_t *out)
{
    if (!s) return 0;
    while (isspace((unsigned char)*s)) s++;
    if (s[0] != '1' || s[1] != '.' || s[2] < '0' || s[2] > '4') return 0;
    const char *e = s + 3;
    while (isspace((unsigned char)*e)) e++;
    if (*e) return 0;
    *out = GPU_API(1, s[2] - '0');
    return 1;
}

int gpucaps_cap_clamped(uint32_t cap, uint32_t device_api) { return cap && strip_patch(cap) > strip_patch(device_api); }

int gpucaps_transfer_bits(uint32_t device_api, int khr_maintenance1)
{
    return strip_patch(device_api) >= GPU_API(1, 1) || khr_maintenance1;
}

const char *gpucaps_name(uint32_t bit)
{
    for (int i = 0; i < GPUCAP_COUNT; i++)
        if (NAMES[i].bit == bit) return NAMES[i].name;
    return NULL;
}

/* Matches one token (already lower-cased, no blanks) to a bit; 0 if unknown. */
static uint32_t token_bit(const char *tok)
{
    if (strcmp(tok, "all") == 0) return GPUCAP_ALL;
    for (int i = 0; i < GPUCAP_COUNT; i++)
        if (strcmp(tok, NAMES[i].name) == 0) return NAMES[i].bit;
    return 0;
}

static void append_unknown(char *buf, size_t n, const char *tok)
{
    if (!buf || !n) return;
    size_t used = strlen(buf);
    if (used + 1 >= n) return;
    (void)snprintf(buf + used, n - used, "%s%s", used ? "," : "", tok);
}

uint32_t gpucaps_parse_disable(const char *s, char *unknown, size_t unknown_len)
{
    if (unknown && unknown_len) unknown[0] = '\0';
    if (!s) return 0;
    uint32_t mask = 0;
    char tok[32] = {0};
    size_t len = 0;
    for (const char *p = s;; p++) {
        if (*p == ',' || *p == '\0') {
            tok[len] = '\0';
            if (len) {
                uint32_t bit = token_bit(tok);
                if (bit) mask |= bit;
                else append_unknown(unknown, unknown_len, tok);
            }
            len = 0;
            if (*p == '\0') break;
        } else if (!isspace((unsigned char)*p) && len + 1 < sizeof tok) {
            tok[len++] = (char)tolower((unsigned char)*p);
        }
    }
    return mask;
}

void gpucaps_query_plan(const gpu_offer *o, gpu_query *q)
{
    memset(q, 0, sizeof *q);
    uint32_t api = gpucaps_device_api(o->device_api, o->instance_api);
    if (api >= GPU_API(1, 1)) q->features2 = GPU_QUERY_CORE;
    else if (o->khr_props2) q->features2 = GPU_QUERY_KHR;
    else return; /* a bare 1.0 instance: only vkGetPhysicalDeviceFeatures */
    q->v12 = api >= GPU_API(1, 2);
    q->v13 = api >= GPU_API(1, 3);
    q->v14 = api >= GPU_API(1, 4);
    q->timeline = !q->v12 && o->khr_timeline_semaphore;
    q->hostreset = !q->v12 && o->ext_host_query_reset;
    q->sync2 = !q->v13 && o->khr_synchronization2;
    /* Dynamic rendering builds on create_renderpass2 and
     * depth_stencil_resolve, core in 1.2 and extensions on 1.1. On 1.0 it
     * would take five more extensions, and drivers stuck at 1.0 predate it. */
    q->dynrend = !q->v13 && o->khr_dynamic_rendering &&
                 (q->v12 || (api >= GPU_API(1, 1) && o->khr_create_renderpass2 && o->khr_depth_stencil_resolve));
    q->portability = o->portability_subset;
}

/* What the device offers at the negotiated version, before overrides. The
 * feature flags are only set where gpucaps_query_plan let them be asked. */
static uint32_t offered(const gpu_offer *o, uint32_t api, gpu_choice *c)
{
    gpu_query q = {0};
    gpucaps_query_plan(o, &q);
    uint32_t m = 0;
    if (o->multi_draw_indirect && o->draw_indirect_first_instance && o->max_draw_indirect_count > 1) m |= GPUCAP_MDI;
    /* synchronization2 and dynamic rendering: core in 1.3, below it the KHR
     * extensions. The feature flags come from either structure. */
    if (o->synchronization2 && (q.v13 || q.sync2)) {
        m |= GPUCAP_SYNC2;
        c->sync2_khr = !q.v13;
    }
    /* Timeline semaphores and host query reset: core in 1.2, below it their
     * extensions. */
    if (o->timeline_semaphore && (q.v12 || q.timeline)) {
        m |= GPUCAP_TIMELINE;
        c->timeline_khr = !q.v12;
    }
    if (o->host_query_reset && (q.v12 || q.hostreset)) {
        m |= GPUCAP_HOSTRESET;
        c->hostreset_ext = !q.v12;
    }
    if (o->dynamic_rendering && (q.v13 || q.dynrend)) {
        m |= GPUCAP_DYNREND;
        c->dynrend_khr = !q.v13;
        c->dynrend_deps = !q.v12;
    }
    if (o->sampler_anisotropy && o->max_sampler_anisotropy >= 2.0f) m |= GPUCAP_ANISO;
    /* MoltenVK emulates host image copy over Metal, and binding memory to
     * such an image crashed in vkBindImageMemory on Apple's paravirtual
     * GPU (CI's macOS runners). Staging costs a few ms once at start-up. */
    if (o->host_image_copy && api >= GPU_API(1, 4) && !o->portability_subset) m |= GPUCAP_HOSTCOPY;
    /* The budget is read through vkGetPhysicalDeviceMemoryProperties2. */
    if (o->ext_memory_budget && q.features2 != GPU_QUERY_NONE) m |= GPUCAP_BUDGET;
    if (o->timestamp_compute_and_graphics && o->timestamp_valid_bits && o->timestamp_period > 0.0f)
        m |= GPUCAP_TIMESTAMPS;
    if (o->pipeline_cache) m |= GPUCAP_PCACHE;
    if (o->present_relaxed) m |= GPUCAP_RELAXED;
    if (o->light_4bit) m |= GPUCAP_LIGHT4;
    /* The shadow sampler is written into its descriptor set, which a
     * portability driver may only allow for immutable samplers; one whose
     * features could not be asked is taken not to. */
    if (o->shadow_depth && (!o->portability_subset || (q.portability && o->mutable_comparison_samplers)))
        m |= GPUCAP_SHADOW;
    return m;
}

void gpucaps_choose(const gpu_offer *o, uint32_t disable, gpu_choice *c)
{
    memset(c, 0, sizeof *c);
    c->instance_api = strip_patch(o->instance_api);
    c->device_api = gpucaps_device_api(o->device_api, o->instance_api);
    c->props2_khr = c->device_api < GPU_API(1, 1);
    gpu_choice found = {0};
    /* Below the floor the renderer refuses the device; offer nothing. */
    uint32_t avail = c->device_api >= GPU_API_MIN ? offered(o, c->device_api, &found) : 0;
    uint32_t m = avail & ~disable;
    /* Dependencies, in an order where each rule sees the result of the ones
     * it depends on. */
    if (!(m & GPUCAP_SYNC2)) m &= ~GPUCAP_DYNREND;
    if (!(m & GPUCAP_TIMESTAMPS)) m &= ~GPUCAP_HOSTRESET;
    c->enabled = m;
    c->disabled = avail & disable;
    c->dynrend_khr = (m & GPUCAP_DYNREND) ? found.dynrend_khr : 0;
    c->dynrend_deps = (m & GPUCAP_DYNREND) ? found.dynrend_deps : 0;
    c->sync2_khr = (m & GPUCAP_SYNC2) ? found.sync2_khr : 0;
    c->timeline_khr = (m & GPUCAP_TIMELINE) ? found.timeline_khr : 0;
    c->hostreset_ext = (m & GPUCAP_HOSTRESET) ? found.hostreset_ext : 0;
    c->anisotropy = 1.0f;
    if (m & GPUCAP_ANISO) c->anisotropy = o->max_sampler_anisotropy < ANISO_MAX ? o->max_sampler_anisotropy : ANISO_MAX;
    c->max_draw_indirect_count = (m & GPUCAP_MDI) ? o->max_draw_indirect_count : 1;
    if (m & GPUCAP_TIMESTAMPS) {
        c->timestamp_ms_per_tick = (double)o->timestamp_period * 1e-6;
        c->timestamp_mask = o->timestamp_valid_bits >= 64 ? UINT64_MAX : (1ull << o->timestamp_valid_bits) - 1u;
    }
}

void gpucaps_summary(const gpu_choice *c, char *buf, size_t n)
{
    if (!buf || !n) return;
    uint32_t m = c->enabled;
    char aniso[24] = {0};
    (void)snprintf(aniso, sizeof aniso, "%dx anisotropic", (int)c->anisotropy);
    /* Order of the README: what saves the most first. */
    const struct {
        uint32_t bit;
        const char *text;
    } parts[] = {
        {GPUCAP_MDI, "multi-draw indirect"},
        {GPUCAP_DYNREND, c->dynrend_khr ? "dynamic rendering (KHR)" : "dynamic rendering"},
        {GPUCAP_SYNC2, c->sync2_khr ? "synchronization2 (KHR)" : "synchronization2"},
        {GPUCAP_PCACHE, "pipeline cache"},
        {GPUCAP_ANISO, aniso},
        {GPUCAP_HOSTCOPY, "host image copy"},
        {GPUCAP_BUDGET, "memory budget"},
        {GPUCAP_TIMESTAMPS, "GPU timestamps"},
        {GPUCAP_RELAXED, "relaxed vsync"},
        {GPUCAP_LIGHT4, "4-bit light"},
        {GPUCAP_SHADOW, "sun shadows"},
        {GPUCAP_TIMELINE, c->timeline_khr ? "timeline semaphores (KHR)" : "timeline semaphores"},
        {GPUCAP_HOSTRESET, c->hostreset_ext ? "host query reset (EXT)" : "host query reset"},
    };
    int len = snprintf(buf, n, "Vulkan %u.%u", GPU_API_MAJOR(c->device_api), GPU_API_MINOR(c->device_api));
    int first = 1;
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        if (!(m & parts[i].bit) || len < 0 || (size_t)len >= n) continue;
        len += snprintf(buf + len, n - (size_t)len, "%s%s", first ? ": " : ", ", parts[i].text);
        first = 0;
    }
}

static uint32_t read_u32(const uint8_t *p)
{
    uint32_t v = 0;
    memcpy(&v, p, sizeof v); /* written by the driver in host byte order */
    return v;
}

int gpucaps_pipeline_cache_ok(const void *data, size_t size, size_t max_size, uint32_t vendor, uint32_t device,
                              const uint8_t uuid[16])
{
    if (!data || size < GPUCACHE_HEADER_SIZE || size > max_size) return 0;
    const uint8_t *p = data;
    uint32_t header_size = read_u32(p);
    /* VK_PIPELINE_CACHE_HEADER_VERSION_ONE */
    if (header_size < GPUCACHE_HEADER_SIZE || header_size > size || read_u32(p + 4) != 1u) return 0;
    if (read_u32(p + 8) != vendor || read_u32(p + 12) != device) return 0;
    return memcmp(p + 16, uuid, 16) == 0;
}

void *gpucaps_pipeline_cache_load(const char *path, size_t max_size, uint32_t vendor, uint32_t device,
                                  const uint8_t uuid[16], size_t *size)
{
    *size = 0;
    uint8_t *buf = mem_alloc(max_size ? max_size : 1);
    long len = save_read_file(path, buf, max_size);
    if (len < 0 || !gpucaps_pipeline_cache_ok(buf, (size_t)len, max_size, vendor, device, uuid)) {
        mem_free(buf);
        return NULL;
    }
    *size = (size_t)len;
    return buf;
}
