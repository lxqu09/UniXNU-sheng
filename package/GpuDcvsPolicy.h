/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure decision policy for the SM8550 Adreno 740 GPU DCVS governor.
 * Shared verbatim by GpuPowerProbe.cpp and host unit tests (tests/gpu_dcvs_policy_host.cpp). */
#ifndef SHENG_GPU_DCVS_POLICY_H
#define SHENG_GPU_DCVS_POLICY_H

#include <stdbool.h>
#include <stdint.h>

enum {
    SHENG_GPU_TOP = 8u,
    SHENG_GPU_THERMAL_GROUP_GPU = 4u,
    SHENG_GPU_THERMAL_NONE = (-2147483647 - 1)
};

static const uint32_t sheng_gpu_mhz[SHENG_GPU_TOP + 1u] = {0u, 220u, 295u, 348u, 401u, 475u, 550u, 615u, 680u};

typedef struct {
    unsigned floor;             /* Idle floor OPP index [1..SHENG_GPU_TOP], default 3 (348 MHz) */
    unsigned active_floor;      /* Active floor OPP index [floor..SHENG_GPU_TOP], default 6 (550 MHz) */
    uint64_t idle_ns;           /* Quiet span before dropping to floor, default 400 ms */
    uint64_t display_bound_ns;  /* Max age of display fence wait to trigger L8 boost, default 250 ms */
    bool display_wake;          /* Enable display-wait early wake & boost */
    int32_t max_mc;             /* GPU cooldown threshold (millidegrees C), default 95000 (95 C) */
    int32_t hyst_mc;            /* Thermal ramp band below max_mc (millidegrees C), default 5000 (5 C -> 90..95 C) */
} ShengGpuDcvsConfig;

typedef struct {
    unsigned cur;
    unsigned hold;
    unsigned span_active;
    bool active;
    bool busy_active;
    uint64_t sum_busy;
    uint64_t sum_ns;
    uint64_t need_mhz;
    uint64_t peak_mhz;
    uint64_t run_ns;
    uint64_t quiet_ns;
    uint64_t disp_age_ns;
    bool touch_active;
    bool wake_active;
    int32_t gpu_mc;
} ShengGpuDcvsInput;

typedef struct {
    unsigned down;
    bool cooling;
} ShengGpuDcvsState;

typedef struct {
    unsigned want;
    unsigned reason;
    bool rested;
    bool display_boosted;
    bool warm_capped;
    bool cooling_sample;
} ShengGpuDcvsDecision;

static inline unsigned sheng_gpu_level_for(uint64_t mhz)
{
    unsigned l = 1u;
    while (l < SHENG_GPU_TOP && sheng_gpu_mhz[l] < mhz) ++l;
    return l;
}

static inline ShengGpuDcvsConfig sheng_gpu_dcvs_make_config(
    unsigned floor,
    unsigned active_floor,
    unsigned idle_ms,
    bool display_wake,
    unsigned max_c,
    unsigned hyst_c)
{
    ShengGpuDcvsConfig cfg;
    if (floor < 1u) floor = 1u;
    if (floor > SHENG_GPU_TOP) floor = SHENG_GPU_TOP;
    if (active_floor < floor) active_floor = floor;
    if (active_floor > SHENG_GPU_TOP) active_floor = SHENG_GPU_TOP;
    if (idle_ms < 80u) idle_ms = 80u;
    if (idle_ms > 5000u) idle_ms = 5000u;
    if (max_c < 70u) max_c = 70u;
    if (max_c > 105u) max_c = 105u;
    if (hyst_c < 2u) hyst_c = 2u;
    if (hyst_c >= max_c - 50u) hyst_c = 5u;
    cfg.floor = floor;
    cfg.active_floor = active_floor;
    cfg.idle_ns = (uint64_t)idle_ms * 1000000ull;
    cfg.display_bound_ns = 250000000ull;
    cfg.display_wake = display_wake;
    cfg.max_mc = (int32_t)max_c * 1000;
    cfg.hyst_mc = (int32_t)hyst_c * 1000;
    return cfg;
}

static inline bool sheng_gpu_dcvs_eligible(const ShengGpuDcvsConfig *cfg, bool cooling, int32_t gpu_mc, unsigned cur)
{
    const int32_t resume_mc = cfg->max_mc - cfg->hyst_mc;
    return !cooling && (gpu_mc == SHENG_GPU_THERMAL_NONE || gpu_mc < resume_mc) && cur < SHENG_GPU_TOP;
}

static inline ShengGpuDcvsDecision sheng_gpu_dcvs_decide(
    const ShengGpuDcvsConfig *cfg,
    const ShengGpuDcvsInput *in,
    ShengGpuDcvsState *st)
{
    ShengGpuDcvsDecision out = {in->cur, 0u, false, false, false, false};
    const bool display_bound = cfg->display_wake && in->active && in->disp_age_ns <= cfg->display_bound_ns;

    if (in->sum_busy * 100ull >= in->sum_ns * 45ull || in->run_ns >= 50000000ull || display_bound) {
        if (display_bound && in->sum_busy * 100ull < in->sum_ns * 45ull && in->cur < SHENG_GPU_TOP)
            out.display_boosted = true;
        out.want = SHENG_GPU_TOP;
        out.reason = 1u;
    } else if (in->sum_busy * 100ull >= in->sum_ns * 25ull && in->cur < SHENG_GPU_TOP) {
        const unsigned stepped = in->cur + 2u <= SHENG_GPU_TOP ? in->cur + 2u : SHENG_GPU_TOP;
        const unsigned by_need = sheng_gpu_level_for(in->need_mhz * 12ull / 10ull);
        out.want = by_need > stepped ? by_need : stepped;
        out.reason = 2u;
    } else if (sheng_gpu_level_for(in->need_mhz * 12ull / 10ull) > in->cur) {
        out.want = sheng_gpu_level_for(in->need_mhz * 12ull / 10ull);
        out.reason = 2u;
    } else if (in->span_active) {
        const unsigned min_active = in->busy_active ? cfg->active_floor : cfg->floor;
        if (in->cur < min_active) {
            out.want = min_active;
            out.reason = 7u;
        } else if (in->cur > min_active && in->peak_mhz * 10ull <= (uint64_t)sheng_gpu_mhz[in->cur - 1u] * 8ull) {
            if (++st->down >= 8u + in->hold) {
                out.want = in->cur - 1u;
                out.reason = 3u;
            }
        } else {
            st->down = 0u;
        }
    } else {
        if (in->quiet_ns >= cfg->idle_ns) {
            out.want = cfg->floor;
            out.reason = 4u;
            out.rested = true;
        }
    }

    if (in->touch_active) {
        out.want = SHENG_GPU_TOP;
        out.reason = 5u;
    } else if (in->wake_active) {
        const uint64_t wake_mhz = (uint64_t)sheng_gpu_mhz[in->cur] * 2ull > 578ull ? (uint64_t)sheng_gpu_mhz[in->cur] * 2ull : 578ull;
        const unsigned wake = sheng_gpu_level_for(wake_mhz);
        if (out.want < wake) {
            out.want = wake;
            out.reason = 6u;
        }
    }
    if (out.want < cfg->floor) {
        out.want = cfg->floor;
        out.reason = 7u;
    }

    /* Smooth thermal headroom envelope using ThermalProbe GPU TSENS:
     * default max_mc=95 C, hyst_mc=5 C (resume_mc=90 C, 15 C below SM8550 110 C critical trip, avoiding throttling during
     * normal 86-89 C gaming equilibrium). Full 680 MHz below 90.5 C, smooth nearest-step cap across 90.5..94.5 C, cooldown >= 95 C. */
    const int32_t resume_mc = cfg->max_mc - cfg->hyst_mc;
    if (in->gpu_mc != SHENG_GPU_THERMAL_NONE) {
        if (in->gpu_mc >= cfg->max_mc) st->cooling = true;
        else if (in->gpu_mc <= resume_mc) st->cooling = false;
        if (st->cooling) {
            if (out.want > cfg->floor) {
                out.want = cfg->floor;
                out.reason = 3u;
            }
            out.cooling_sample = true;
        } else if (in->gpu_mc > resume_mc) {
            const uint32_t headroom = (uint32_t)(cfg->max_mc - in->gpu_mc);
            const uint32_t span_levels = (uint32_t)(SHENG_GPU_TOP - cfg->floor);
            const uint32_t step = (span_levels * headroom + (uint32_t)cfg->hyst_mc / 2u) / (uint32_t)cfg->hyst_mc;
            unsigned limit = cfg->floor + (unsigned)step;
            if (limit > SHENG_GPU_TOP) limit = SHENG_GPU_TOP;
            if (out.want > limit) {
                out.want = limit;
                out.reason = 3u;
                out.warm_capped = true;
            }
        }
    } else {
        st->cooling = false;
    }
    return out;
}

#endif /* SHENG_GPU_DCVS_POLICY_H */
