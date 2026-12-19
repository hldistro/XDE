#ifndef VANE_PROFILE_H
#define VANE_PROFILE_H

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

typedef struct vane_compositor_s vane_compositor_t;


static inline uint64_t vane_profile_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}



typedef struct {
    double frame_ms;   
    double x11_ms;     
    double update_ms;  
    double blur_ms;    
    double windows_ms; 
    double present_ms; 
} vane_frame_timings_t;



typedef struct vane_profile_s {
    bool enabled;                
    bool verbose;                
    uint32_t report_interval_ms; 

    
    vane_frame_timings_t current;

    
    uint64_t t_frame_start_ns;
    uint64_t t_x11_start_ns;
    uint64_t t_update_start_ns;
    uint64_t t_render_start_ns;
    uint64_t t_blur_start_ns;
    uint64_t t_present_start_ns;

    
    uint64_t accum_x11_ns;
    uint64_t accum_update_ns;
    uint64_t accum_blur_ns;
    uint64_t accum_windows_ns;
    uint64_t accum_present_ns;

    
    uint64_t last_report_ns;
    uint32_t sample_count;
    double sum_frame_ms;
    double sum_x11_ms;
    double sum_update_ms;
    double sum_blur_ms;
    double sum_windows_ms;
    double sum_present_ms;

    
    double min_frame_ms;
    double max_frame_ms;

    
    vane_frame_timings_t avg;
    double fps;
} vane_profile_t;



void vane_profile_init(vane_profile_t* p);


void vane_profile_frame_begin(vane_compositor_t* comp);
void vane_profile_frame_end(vane_compositor_t* comp);


void vane_profile_x11_begin(vane_compositor_t* comp);
void vane_profile_x11_end(vane_compositor_t* comp);

void vane_profile_update_begin(vane_compositor_t* comp);
void vane_profile_update_end(vane_compositor_t* comp);

void vane_profile_windows_begin(vane_compositor_t* comp);
void vane_profile_windows_end(vane_compositor_t* comp);

void vane_profile_blur_begin(vane_compositor_t* comp);
void vane_profile_blur_end(vane_compositor_t* comp);

void vane_profile_present_begin(vane_compositor_t* comp);
void vane_profile_present_end(vane_compositor_t* comp);


void vane_profile_print_timings(vane_compositor_t* comp, const vane_frame_timings_t* t, double fps, uint32_t samples);

#endif 
