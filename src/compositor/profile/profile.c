#define _POSIX_C_SOURCE 200809L

#include "profile.h"
#include "../core/compositor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void vane_profile_init(vane_profile_t* p) {
    if (!p)
        return;
    memset(p, 0, sizeof(*p));

    p->report_interval_ms = 1000; 
    p->min_frame_ms = 999999.0;
    p->max_frame_ms = 0.0;

    
    const char* env_prof = getenv("VANE_PROFILE");
    const char* env_timings = getenv("VANE_TIMINGS");
    if ((env_prof && env_prof[0] && strcmp(env_prof, "0") != 0) ||
        (env_timings && env_timings[0] && strcmp(env_timings, "0") != 0)) {
        p->enabled = true;
    }

    const char* env_verb = getenv("VANE_PROFILE_VERBOSE");
    if (env_verb && env_verb[0] && strcmp(env_verb, "0") != 0) {
        p->verbose = true;
    }

    const char* env_interval = getenv("VANE_PROFILE_INTERVAL_MS");
    if (env_interval && env_interval[0]) {
        int val = atoi(env_interval);
        if (val > 0)
            p->report_interval_ms = (uint32_t)val;
    }
}

void vane_profile_frame_begin(vane_compositor_t* comp) {
    if (!comp)
        return;
    vane_profile_t* p = &comp->profile;

    p->t_frame_start_ns = vane_profile_monotonic_ns();
    p->accum_x11_ns = 0;
    p->accum_update_ns = 0;
    p->accum_blur_ns = 0;
    p->accum_windows_ns = 0;
    p->accum_present_ns = 0;
}

void vane_profile_x11_begin(vane_compositor_t* comp) {
    if (!comp)
        return;
    comp->profile.t_x11_start_ns = vane_profile_monotonic_ns();
}

void vane_profile_x11_end(vane_compositor_t* comp) {
    if (!comp)
        return;
    vane_profile_t* p = &comp->profile;
    if (p->t_x11_start_ns > 0) {
        p->accum_x11_ns += (vane_profile_monotonic_ns() - p->t_x11_start_ns);
        p->t_x11_start_ns = 0;
    }
}

void vane_profile_update_begin(vane_compositor_t* comp) {
    if (!comp)
        return;
    comp->profile.t_update_start_ns = vane_profile_monotonic_ns();
}

void vane_profile_update_end(vane_compositor_t* comp) {
    if (!comp)
        return;
    vane_profile_t* p = &comp->profile;
    if (p->t_update_start_ns > 0) {
        p->accum_update_ns += (vane_profile_monotonic_ns() - p->t_update_start_ns);
        p->t_update_start_ns = 0;
    }
}

void vane_profile_windows_begin(vane_compositor_t* comp) {
    if (!comp)
        return;
    comp->profile.t_render_start_ns = vane_profile_monotonic_ns();
}

void vane_profile_windows_end(vane_compositor_t* comp) {
    if (!comp)
        return;
    vane_profile_t* p = &comp->profile;
    if (p->t_render_start_ns > 0) {
        uint64_t total_render_ns = vane_profile_monotonic_ns() - p->t_render_start_ns;
        if (total_render_ns >= p->accum_blur_ns) {
            p->accum_windows_ns += (total_render_ns - p->accum_blur_ns);
        } else {
            p->accum_windows_ns += 0;
        }
        p->t_render_start_ns = 0;
    }
}

void vane_profile_blur_begin(vane_compositor_t* comp) {
    if (!comp)
        return;
    comp->profile.t_blur_start_ns = vane_profile_monotonic_ns();
}

void vane_profile_blur_end(vane_compositor_t* comp) {
    if (!comp)
        return;
    vane_profile_t* p = &comp->profile;
    if (p->t_blur_start_ns > 0) {
        p->accum_blur_ns += (vane_profile_monotonic_ns() - p->t_blur_start_ns);
        p->t_blur_start_ns = 0;
    }
}

void vane_profile_present_begin(vane_compositor_t* comp) {
    if (!comp)
        return;
    comp->profile.t_present_start_ns = vane_profile_monotonic_ns();
}

void vane_profile_present_end(vane_compositor_t* comp) {
    if (!comp)
        return;
    vane_profile_t* p = &comp->profile;
    if (p->t_present_start_ns > 0) {
        p->accum_present_ns += (vane_profile_monotonic_ns() - p->t_present_start_ns);
        p->t_present_start_ns = 0;
    }
}

void vane_profile_print_timings(vane_compositor_t* comp, const vane_frame_timings_t* t, double fps, uint32_t samples) {
    if (!t)
        return;

    double active_work_ms = t->x11_ms + t->update_ms + t->blur_ms + t->windows_ms;

    int total_managed = 0;
    int mapped_count = 0;
    int anim_count = 0;
    int destroying_count = 0;
    if (comp) {
        total_managed = comp->window_count;
        for (int i = 0; i < comp->window_count; ++i) {
            if (comp->windows[i].mapped)
                mapped_count++;
            if (comp->windows[i].anim_queue.active || comp->windows[i].geom_animating)
                anim_count++;
            if (comp->windows[i].destroying)
                destroying_count++;
        }
    }

    if (samples > 1) {
        fprintf(stderr,
                "\n[vane-profile] Frame timings (avg over %u frames, %.1f FPS):\n"
                "  windows:     %d (mapped=%d, anim=%d, destroying=%d)\n"
                "  frame:       %6.2f ms\n"
                "  active work: %6.2f ms\n"
                "  X11:         %6.2f ms\n"
                "  update:      %6.2f ms\n"
                "  blur:        %6.2f ms\n"
                "  windows:     %6.2f ms\n"
                "  present:     %6.2f ms (vsync wait / swap)\n",
                samples, fps, total_managed, mapped_count, anim_count, destroying_count, t->frame_ms, active_work_ms,
                t->x11_ms, t->update_ms, t->blur_ms, t->windows_ms, t->present_ms);
        if (comp && anim_count > 0) {
            uint64_t now_us = vane_profile_monotonic_ns() / 1000ULL;
            for (int i = 0; i < comp->window_count; ++i) {
                vane_win_t* w = &comp->windows[i];
                if (w->anim_queue.active || w->geom_animating) {
                    if (w->geom_animating) {
                        uint64_t dur_us =
                            ((uint64_t)w->geom_anim_duration_ms > 0 ? (uint64_t)w->geom_anim_duration_ms : 100) * 1000;
                        uint64_t elapsed_us = (now_us > w->geom_anim_start_us) ? (now_us - w->geom_anim_start_us) : 0;
                        float progress = (float)elapsed_us / (float)dur_us;
                        fprintf(stderr,
                                "    [anim-win] 0x%x (geom=1, mapped=%d, start_us=%llu, now_us=%llu, elapsed=%lluus, "
                                "dur_ms=%u, progress=%.2f)\n",
                                w->id, w->mapped, (unsigned long long)w->geom_anim_start_us, (unsigned long long)now_us,
                                (unsigned long long)elapsed_us, w->geom_anim_duration_ms, progress);
                    } else {
                        uint64_t dur_us = ((uint64_t)w->anim_queue.steps[w->anim_queue.current_step].duration_ms > 0 ?
                                               (uint64_t)w->anim_queue.steps[w->anim_queue.current_step].duration_ms :
                                               200) *
                                          1000;
                        uint64_t elapsed_us =
                            (now_us > w->anim_queue.step_start_us) ? (now_us - w->anim_queue.step_start_us) : 0;
                        float progress = (float)elapsed_us / (float)dur_us;
                        fprintf(stderr,
                                "    [anim-win] 0x%x (queue=1, step=%d/%d, mapped=%d, start_us=%llu, now_us=%llu, "
                                "elapsed=%lluus, progress=%.2f)\n",
                                w->id, w->anim_queue.current_step, w->anim_queue.step_count, w->mapped,
                                (unsigned long long)w->anim_queue.step_start_us, (unsigned long long)now_us,
                                (unsigned long long)elapsed_us, progress);
                    }
                }
            }
        }
    } else {
        fprintf(stderr,
                "frame:       %6.2f ms (active: %6.2f ms, windows=%d, mapped=%d, anim=%d)\n"
                "X11:         %6.2f ms\n"
                "update:      %6.2f ms\n"
                "blur:        %6.2f ms\n"
                "windows:     %6.2f ms\n"
                "present:     %6.2f ms (vsync wait / swap)\n",
                t->frame_ms, active_work_ms, total_managed, mapped_count, anim_count, t->x11_ms, t->update_ms,
                t->blur_ms, t->windows_ms, t->present_ms);
    }
}

void vane_profile_frame_end(vane_compositor_t* comp) {
    if (!comp)
        return;
    vane_profile_t* p = &comp->profile;

    uint64_t now_ns = vane_profile_monotonic_ns();
    if (p->t_frame_start_ns == 0)
        return;

    uint64_t total_frame_ns = now_ns - p->t_frame_start_ns;
    p->t_frame_start_ns = 0;

    p->current.frame_ms = (double)total_frame_ns / 1000000.0;
    p->current.x11_ms = (double)p->accum_x11_ns / 1000000.0;
    p->current.update_ms = (double)p->accum_update_ns / 1000000.0;
    p->current.blur_ms = (double)p->accum_blur_ns / 1000000.0;
    p->current.windows_ms = (double)p->accum_windows_ns / 1000000.0;
    p->current.present_ms = (double)p->accum_present_ns / 1000000.0;

    if (!p->enabled)
        return;

    if (p->verbose) {
        vane_profile_print_timings(comp, &p->current, 0.0, 1);
        return;
    }

    if (p->last_report_ns == 0) {
        p->last_report_ns = now_ns;
    }

    p->sample_count++;
    p->sum_frame_ms += p->current.frame_ms;
    p->sum_x11_ms += p->current.x11_ms;
    p->sum_update_ms += p->current.update_ms;
    p->sum_blur_ms += p->current.blur_ms;
    p->sum_windows_ms += p->current.windows_ms;
    p->sum_present_ms += p->current.present_ms;

    if (p->current.frame_ms < p->min_frame_ms)
        p->min_frame_ms = p->current.frame_ms;
    if (p->current.frame_ms > p->max_frame_ms)
        p->max_frame_ms = p->current.frame_ms;

    uint64_t elapsed_ns = now_ns - p->last_report_ns;
    uint64_t interval_ns = (uint64_t)p->report_interval_ms * 1000000ULL;

    if (elapsed_ns >= interval_ns && p->sample_count > 0) {
        p->avg.frame_ms = p->sum_frame_ms / (double)p->sample_count;
        p->avg.x11_ms = p->sum_x11_ms / (double)p->sample_count;
        p->avg.update_ms = p->sum_update_ms / (double)p->sample_count;
        p->avg.blur_ms = p->sum_blur_ms / (double)p->sample_count;
        p->avg.windows_ms = p->sum_windows_ms / (double)p->sample_count;
        p->avg.present_ms = p->sum_present_ms / (double)p->sample_count;

        p->fps = (double)p->sample_count / ((double)elapsed_ns / 1000000000.0);

        vane_profile_print_timings(comp, &p->avg, p->fps, p->sample_count);

        
        p->sample_count = 0;
        p->sum_frame_ms = 0.0;
        p->sum_x11_ms = 0.0;
        p->sum_update_ms = 0.0;
        p->sum_blur_ms = 0.0;
        p->sum_windows_ms = 0.0;
        p->sum_present_ms = 0.0;
        p->min_frame_ms = 999999.0;
        p->max_frame_ms = 0.0;
        p->last_report_ns = now_ns;
    }
}
