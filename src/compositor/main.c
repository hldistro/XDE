

#define _POSIX_C_SOURCE 200809L

#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/compositor.h"
#include "ipc/vane_protocol.h"

bool vane_debug_mode = false;

/* Print usage help describing command-line options. */
static void print_help(const char* prog) {
    printf("Usage: %s [options]\n\n", prog);
    printf("Vane Compositor — Fast, smooth, WM-agnostic X11/GLX compositor\n\n");
    printf("Options:\n");
    printf("  -a, --adapter <name>       Specify WM adapter (e.g. 'i3', 'auto', 'none'). Default: auto\n");
    printf("  -c, --config <file>        Path to custom config.lua\n");
    printf("  -d, --debug                Enable verbose debug logging output\n");
    printf("  -p, --profile, --timings   Enable live frame timings profiling output\n");
    printf("      --verbose-timings      Print detailed timings for every single frame\n");
    printf("      --interval <ms>        Set profiling report aggregation window in ms (default: 1000)\n");
    printf("  -v, --version              Print version and exit\n");
    printf("  -h, --help                 Show this help message and exit\n\n");
    printf("Examples:\n");
    printf("  %s                         # Run normally\n", prog);
    printf("  %s -d                      # Run with verbose debug prints enabled\n", prog);
    printf("  %s -p                      # Run with frame timings profiling enabled\n", prog);
    printf("  %s -a i3                   # Force launch i3 adapter\n", prog);
    printf("  %s -a none                 # Run compositor without any adapter\n", prog);
    printf("  %s -c ~/.config/vane/config.lua\n", prog);
}

/* Print compositor and protocol version to stdout. */
static void print_version(void) {
    printf("Vane Compositor v%d.0 (Protocol v%d)\n", VANE_IPC_VERSION, VANE_IPC_VERSION);
    printf("Built with OpenGL/GLX, XCB, Lua scripting engine, and Frame Profiler\n");
}

int main(int argc, char* argv[]) {
    const char* adapter_choice = "auto";
    const char* config_path = NULL;
    bool enable_profile = false;
    bool verbose_timings = false;
    uint32_t profile_interval_ms = 0;

    /* Enable debug mode via VANE_DEBUG environment variable */
    const char* env_debug = getenv("VANE_DEBUG");
    if (env_debug && env_debug[0] && strcmp(env_debug, "0") != 0) {
        vane_debug_mode = true;
    }

    enum {
        OPT_VERBOSE_TIMINGS = 1001,
        OPT_TIMINGS = 1002,
        OPT_INTERVAL = 1003,
    };

    static struct option long_options[] = {{"adapter", required_argument, 0, 'a'},
                                           {"config", required_argument, 0, 'c'},
                                           {"debug", no_argument, 0, 'd'},
                                           {"profile", no_argument, 0, 'p'},
                                           {"timings", no_argument, 0, OPT_TIMINGS},
                                           {"verbose-timings", no_argument, 0, OPT_VERBOSE_TIMINGS},
                                           {"interval", required_argument, 0, OPT_INTERVAL},
                                           {"version", no_argument, 0, 'v'},
                                           {"help", no_argument, 0, 'h'},
                                           {0, 0, 0, 0}};

    int opt;
    int option_index = 0;
    while ((opt = getopt_long(argc, argv, "a:c:dpvh", long_options, &option_index)) != -1) {
        switch (opt) {
        case 'a':
            adapter_choice = optarg;
            break;
        case 'c':
            config_path = optarg;
            break;
        case 'd':
            vane_debug_mode = true;
            break;
        case 'p':
        case OPT_TIMINGS:
            enable_profile = true;
            break;
        case OPT_VERBOSE_TIMINGS:
            enable_profile = true;
            verbose_timings = true;
            break;
        case OPT_INTERVAL:
            profile_interval_ms = (uint32_t)atoi(optarg);
            break;
        case 'v':
            print_version();
            return 0;
        case 'h':
            print_help(argv[0]);
            return 0;
        default:
            print_help(argv[0]);
            return 1;
        }
    }

    if (vane_debug_mode) {
        fprintf(stderr,
                "╔══════════════════════════════════════════════╗\n"
                "║       Vane Compositor v%d.0 — X11/GLX        ║\n"
                "╚══════════════════════════════════════════════╝\n",
                VANE_IPC_VERSION);
    }

    vane_compositor_t comp;
    memset(&comp, 0, sizeof(comp));

    if (!vane_compositor_init(&comp, adapter_choice, config_path)) {
        fprintf(stderr, "[vane] Failed to initialize compositor\n");
        return 1;
    }

    comp.profile_cli_enabled = enable_profile;
    comp.profile_cli_verbose = verbose_timings;
    comp.profile_cli_interval_ms = profile_interval_ms;
    if (enable_profile) {
        comp.profile.enabled = true;
    }
    if (verbose_timings) {
        comp.profile.verbose = true;
    }
    if (profile_interval_ms > 0) {
        comp.profile.report_interval_ms = profile_interval_ms;
    }

    vane_compositor_run(&comp);

    vane_compositor_destroy(&comp);

    vane_debug("[vane] Clean shutdown\n");
    return 0;
}
