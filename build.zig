const std = @import("std");

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    b.installDirectory(.{
        .source_dir = b.path("assets"),
        .install_dir = .prefix,
        .install_subdir = "share/xde/assets",
    });
    b.installFile("config/compositor.lua", "share/xde/config/compositor.lua");
    const settings_files = [_][]const u8{
        "main.c",
        "common/xde_ipc.c",
        "common/xde_system_theme.c",
        "spotlight/apps.c",
        "ui/settings/settings_app.c",
        "ui/system_status.c",
        "ui/panelbar/net_backend.c",
        "ui/settings/settings_widgets.c",
        "ui/settings/settings_backend_hw.c",
        "ui/settings/settings_backend_sys.c",
        "ui/settings/pages_appearance.c",
        "ui/settings/pages_desktop.c",
        "ui/settings/pages_devices.c",
        "ui/settings/pages_network.c",
        "ui/settings/pages_apps_privacy.c",
        "ui/settings/pages_power_a11y_sys.c",
        "ui/widgets/button/button.c",
        "ui/widgets/switch/switch.c",
        "ui/widgets/slider/slider.c",
    };
    const flags = [_][]const u8{
        "-std=c11",
        "-Wall",
        "-Wno-unused-variable",
    };
    const settings_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    settings_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &settings_files,
        .flags = &flags,
    });
    settings_mod.addIncludePath(b.path("third-party"));
    settings_mod.addIncludePath(b.path("src"));
    settings_mod.linkSystemLibrary("SDL3", .{});
    settings_mod.linkSystemLibrary("SDL3_ttf", .{});
    settings_mod.linkSystemLibrary("SDL3_image", .{});
    settings_mod.linkSystemLibrary("X11", .{});
    settings_mod.linkSystemLibrary("m", .{});

    const settings_exe = b.addExecutable(.{ .name = "xde-settings", .root_module = settings_mod });
    b.installArtifact(settings_exe);

    const run_settings_cmd = b.addRunArtifact(settings_exe);
    run_settings_cmd.step.dependOn(b.getInstallStep());
    run_settings_cmd.addPassthruArgs();

    const run_settings_step = b.step("run-settings", "Run xde-settings");
    run_settings_step.dependOn(&run_settings_cmd.step);

    const panel_files = [_][]const u8{
        "common/xde_ipc.c",
        "common/xde_widget_ipc.c",
        "common/xde_icon_lookup.c",
        "ui/panelbar/panel_main.c",
        "ui/panelbar/date_center.c",
        "ui/panelbar/weather.c",
        "ui/panelbar/panelbar.c",
        "ui/panelbar/panel_widgets.c",
        "ui/panelbar/taskbar.c",
        "ui/panelbar/net_backend.c",
        "ui/panelbar/net_popup.c",
        "ui/x11_icon.c",
        "ui/task_switcher/task_switcher.c",
        "ui/system_status.c",
        "ui/widgets/slider/slider.c",
        "ui/widgets/switch/switch.c",
        "ui/widgets/xde_widget_ui.c",
    };
    const panel_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    panel_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &panel_files,
        .flags = &flags,
    });
    panel_mod.addIncludePath(b.path("third-party"));
    panel_mod.addIncludePath(b.path("src"));
    panel_mod.linkSystemLibrary("SDL3", .{});
    panel_mod.linkSystemLibrary("SDL3_ttf", .{});
    panel_mod.linkSystemLibrary("SDL3_image", .{});
    panel_mod.linkSystemLibrary("X11", .{});
    panel_mod.linkSystemLibrary("Xi", .{});
    panel_mod.linkSystemLibrary("Xext", .{});
    panel_mod.linkSystemLibrary("gio-2.0", .{ .use_pkg_config = .force });
    panel_mod.linkSystemLibrary("libcurl", .{ .use_pkg_config = .force });
    panel_mod.linkSystemLibrary("Xcomposite", .{});
    panel_mod.linkSystemLibrary("libcjson", .{});
    panel_mod.linkSystemLibrary("m", .{});

    const panel_exe = b.addExecutable(.{ .name = "xde-panelbar", .root_module = panel_mod });
    b.installArtifact(panel_exe);

    const run_panel_cmd = b.addRunArtifact(panel_exe);
    run_panel_cmd.step.dependOn(b.getInstallStep());
    run_panel_cmd.addPassthruArgs();

    const run_panel_step = b.step("run-panelbar", "Run xde-panelbar");
    run_panel_step.dependOn(&run_panel_cmd.step);

    const wm_files = [_][]const u8{
        "common/xde_ipc.c",
        "common/xde_widget_ipc.c",
        "common/xde_system_theme.c",
        "common/xde_icon_lookup.c",
        "desktop/main.c",
        "desktop/core/desktop.c",
        "desktop/client/client.c",
        "desktop/decor/decor.c",
        "desktop/decor/decor_icon.c",
        "desktop/layout/layout.c",
        "desktop/ewmh/ewmh.c",
        "desktop/input/keybinds.c",
        "desktop/events/events.c",
    };
    const wm_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    wm_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &wm_files,
        .flags = &flags,
    });
    wm_mod.addIncludePath(b.path("src"));
    wm_mod.linkSystemLibrary("xcb", .{});
    wm_mod.linkSystemLibrary("xcb-ewmh", .{});
    wm_mod.linkSystemLibrary("xcb-icccm", .{});
    wm_mod.linkSystemLibrary("xcb-keysyms", .{});
    wm_mod.linkSystemLibrary("xcb-cursor", .{});
    wm_mod.linkSystemLibrary("cairo-xcb", .{});
    wm_mod.linkSystemLibrary("pangocairo", .{});
    wm_mod.linkSystemLibrary("librsvg-2.0", .{});
    wm_mod.linkSystemLibrary("libcjson", .{});

    const wm_exe = b.addExecutable(.{ .name = "xde-wm", .root_module = wm_mod });
    b.installArtifact(wm_exe);

    const run_wm_cmd = b.addRunArtifact(wm_exe);
    run_wm_cmd.step.dependOn(b.getInstallStep());
    run_wm_cmd.addPassthruArgs();

    const run_wm_step = b.step("run-wm", "Run xde-wm");
    run_wm_step.dependOn(&run_wm_cmd.step);

    const comp_files = [_][]const u8{
        "compositor/main.c",
        "compositor/core/compositor.c",
        "compositor/render/renderer.c",
        "compositor/render/blur.c",
        "compositor/config/config.c",
        "compositor/ipc/ipc.c",
        "compositor/profile/profile.c",
    };
    const comp_flags = [_][]const u8{
        "-std=c11",
        "-D_GNU_SOURCE",
        "-Wall",
        "-Wextra",
        "-Wno-unused-parameter",
    };
    const comp_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    comp_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &comp_files,
        .flags = &comp_flags,
    });
    comp_mod.addIncludePath(b.path("src/compositor"));
    comp_mod.linkSystemLibrary("xcb", .{});
    comp_mod.linkSystemLibrary("xcb-composite", .{});
    comp_mod.linkSystemLibrary("xcb-damage", .{});
    comp_mod.linkSystemLibrary("xcb-xfixes", .{});
    comp_mod.linkSystemLibrary("X11-xcb", .{});
    comp_mod.linkSystemLibrary("X11", .{});
    comp_mod.linkSystemLibrary("GL", .{});
    comp_mod.linkSystemLibrary("GLX", .{});
    comp_mod.linkSystemLibrary("libcjson", .{});
    comp_mod.linkSystemLibrary("lua", .{});
    comp_mod.linkSystemLibrary("m", .{});

    const comp_exe = b.addExecutable(.{ .name = "xde-compositor", .root_module = comp_mod });
    b.installArtifact(comp_exe);

    const run_comp_cmd = b.addRunArtifact(comp_exe);
    run_comp_cmd.step.dependOn(b.getInstallStep());
    run_comp_cmd.addPassthruArgs();

    const run_comp_step = b.step("run-compositor", "Run xde-compositor");
    run_comp_step.dependOn(&run_comp_cmd.step);

    const showcase_files = [_][]const u8{
        "blur_showcase/main.c",
        "blur_showcase/config_edit.c",
        "ui/widgets/button/button.c",
        "ui/widgets/slider/slider.c",
        "ui/widgets/switch/switch.c",
    };
    const showcase_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    showcase_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &showcase_files,
        .flags = &flags,
    });
    showcase_mod.addIncludePath(b.path("third-party"));
    showcase_mod.addIncludePath(b.path("src"));
    showcase_mod.linkSystemLibrary("SDL3", .{});
    showcase_mod.linkSystemLibrary("SDL3_ttf", .{});
    showcase_mod.linkSystemLibrary("SDL3_image", .{});
    showcase_mod.linkSystemLibrary("X11", .{});
    showcase_mod.linkSystemLibrary("libcjson", .{});
    showcase_mod.linkSystemLibrary("lua", .{});
    showcase_mod.linkSystemLibrary("m", .{});

    const showcase_exe = b.addExecutable(.{ .name = "xde-blur-showcase", .root_module = showcase_mod });
    b.installArtifact(showcase_exe);

    const run_showcase_cmd = b.addRunArtifact(showcase_exe);
    run_showcase_cmd.step.dependOn(b.getInstallStep());
    run_showcase_cmd.addPassthruArgs();

    const run_showcase_step = b.step("run-blur-showcase", "Run xde-blur-showcase");
    run_showcase_step.dependOn(&run_showcase_cmd.step);

    const config_test_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    config_test_mod.addCSourceFiles(.{
        .files = &.{ "tests/blur_config_edit.c", "src/blur_showcase/config_edit.c" },
        .flags = &flags,
    });
    config_test_mod.addIncludePath(b.path("src"));
    config_test_mod.linkSystemLibrary("lua", .{});
    const config_test = b.addExecutable(.{ .name = "blur-config-test", .root_module = config_test_mod });
    const test_step = b.step("test", "Run regression tests");
    test_step.dependOn(&b.addRunArtifact(config_test).step);

    const adapter_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    adapter_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &.{"compositor/adapters/vane_i3_adapter.c"},
        .flags = &comp_flags,
    });
    adapter_mod.linkSystemLibrary("libcjson", .{});
    const adapter_exe = b.addExecutable(.{ .name = "vane-adapter-i3", .root_module = adapter_mod });
    b.installArtifact(adapter_exe);

    const spot_files = [_][]const u8{
        "common/xde_ipc.c",
        "spotlight/main.c",
        "spotlight/apps.c",
    };
    const spot_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    spot_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &spot_files,
        .flags = &flags,
    });
    spot_mod.addIncludePath(b.path("third-party"));
    spot_mod.addIncludePath(b.path("src"));
    spot_mod.linkSystemLibrary("SDL3", .{});
    spot_mod.linkSystemLibrary("SDL3_ttf", .{});
    spot_mod.linkSystemLibrary("SDL3_image", .{});
    spot_mod.linkSystemLibrary("X11", .{});
    spot_mod.linkSystemLibrary("m", .{});

    const spot_exe = b.addExecutable(.{ .name = "xde-spotlight", .root_module = spot_mod });
    b.installArtifact(spot_exe);

    const run_spot_cmd = b.addRunArtifact(spot_exe);
    run_spot_cmd.step.dependOn(b.getInstallStep());
    run_spot_cmd.addPassthruArgs();

    const run_spot_step = b.step("run-spotlight", "Run xde-spotlight");
    run_spot_step.dependOn(&run_spot_cmd.step);

    const notifyd_files = [_][]const u8{
        "common/xde_ipc.c",
        "common/xde_icon_lookup.c",
        "notifyd/main.c",
        "notifyd/notify_dbus.c",
    };
    const notifyd_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    notifyd_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &notifyd_files,
        .flags = &flags,
    });
    notifyd_mod.addIncludePath(b.path("third-party"));
    notifyd_mod.addIncludePath(b.path("src"));
    notifyd_mod.linkSystemLibrary("SDL3", .{});
    notifyd_mod.linkSystemLibrary("SDL3_ttf", .{});
    notifyd_mod.linkSystemLibrary("SDL3_image", .{});
    notifyd_mod.linkSystemLibrary("X11", .{});
    notifyd_mod.linkSystemLibrary("dbus-1", .{});
    notifyd_mod.linkSystemLibrary("m", .{});

    const notifyd_exe = b.addExecutable(.{ .name = "xde-notifyd", .root_module = notifyd_mod });
    b.installArtifact(notifyd_exe);

    const run_notifyd_cmd = b.addRunArtifact(notifyd_exe);
    run_notifyd_cmd.step.dependOn(b.getInstallStep());
    run_notifyd_cmd.addPassthruArgs();

    const run_notifyd_step = b.step("run-notifyd", "Run xde-notifyd");
    run_notifyd_step.dependOn(&run_notifyd_cmd.step);

    const desktop_files = [_][]const u8{
        "common/xde_ipc.c",
        "common/xde_widget_ipc.c",
        "common/xde_icon_lookup.c",
        "ui/desktop/desktop_main.c",
        "ui/desktop/desktop_fs.c",
        "ui/desktop/desktop_icons.c",
        "ui/desktop/desktop_menu.c",
        "ui/desktop/desktop_widgets.c",
        "ui/widgets/xde_widget_ui.c",
        "ui/widgets/switch/switch.c",
        "ui/widgets/slider/slider.c",
    };
    const desktop_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    desktop_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &desktop_files,
        .flags = &flags,
    });
    desktop_mod.addIncludePath(b.path("third-party"));
    desktop_mod.addIncludePath(b.path("src"));
    desktop_mod.linkSystemLibrary("SDL3", .{});
    desktop_mod.linkSystemLibrary("SDL3_ttf", .{});
    desktop_mod.linkSystemLibrary("SDL3_image", .{});
    desktop_mod.linkSystemLibrary("X11", .{});
    desktop_mod.linkSystemLibrary("libcjson", .{});
    desktop_mod.linkSystemLibrary("m", .{});

    const desktop_exe = b.addExecutable(.{ .name = "xde-desktop", .root_module = desktop_mod });
    b.installArtifact(desktop_exe);

    const run_desktop_cmd = b.addRunArtifact(desktop_exe);
    run_desktop_cmd.step.dependOn(b.getInstallStep());
    run_desktop_cmd.addPassthruArgs();

    const run_desktop_step = b.step("run-desktop", "Run xde-desktop");
    run_desktop_step.dependOn(&run_desktop_cmd.step);

    const screenshot_files = [_][]const u8{
        "common/xde_ipc.c",
        "screenshot/main.c",
        "screenshot/capture.c",
        "screenshot/overlay.c",
        "screenshot/clipboard.c",
        "screenshot/notify.c",
    };
    const screenshot_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    screenshot_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &screenshot_files,
        .flags = &flags,
    });
    screenshot_mod.addIncludePath(b.path("src"));
    screenshot_mod.linkSystemLibrary("X11", .{});
    screenshot_mod.linkSystemLibrary("cairo", .{});
    screenshot_mod.linkSystemLibrary("dbus-1", .{});
    screenshot_mod.linkSystemLibrary("m", .{});

    const screenshot_exe = b.addExecutable(.{ .name = "xde-screenshot", .root_module = screenshot_mod });
    b.installArtifact(screenshot_exe);

    const run_screenshot_cmd = b.addRunArtifact(screenshot_exe);
    run_screenshot_cmd.step.dependOn(b.getInstallStep());
    run_screenshot_cmd.addPassthruArgs();

    const run_screenshot_step = b.step("run-screenshot", "Run xde-screenshot");
    run_screenshot_step.dependOn(&run_screenshot_cmd.step);

    const clipboard_files = [_][]const u8{
        "common/xde_ipc.c",
        "clipboard/main.c",
        "clipboard/history.c",
        "clipboard/x11_clip.c",
    };
    const clipboard_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    clipboard_mod.addCSourceFiles(.{
        .root = b.path("src"),
        .files = &clipboard_files,
        .flags = &flags,
    });
    clipboard_mod.addIncludePath(b.path("third-party"));
    clipboard_mod.addIncludePath(b.path("src"));
    clipboard_mod.linkSystemLibrary("SDL3", .{});
    clipboard_mod.linkSystemLibrary("SDL3_ttf", .{});
    clipboard_mod.linkSystemLibrary("SDL3_image", .{});
    clipboard_mod.linkSystemLibrary("X11", .{});
    clipboard_mod.linkSystemLibrary("Xfixes", .{});
    clipboard_mod.linkSystemLibrary("Xtst", .{});
    clipboard_mod.linkSystemLibrary("m", .{});

    const clipboard_exe = b.addExecutable(.{ .name = "xde-clipboardd", .root_module = clipboard_mod });
    b.installArtifact(clipboard_exe);

    const run_clipboard_cmd = b.addRunArtifact(clipboard_exe);
    run_clipboard_cmd.step.dependOn(b.getInstallStep());
    run_clipboard_cmd.addPassthruArgs();

    const run_clipboard_step = b.step("run-clipboard", "Run xde-clipboardd");
    run_clipboard_step.dependOn(&run_clipboard_cmd.step);

    const install_session = b.addSystemCommand(&.{ "sudo", "--", "sh" });
    install_session.addFileArg(b.path("session/install.sh"));
    install_session.addDirectoryArg(.{ .relative = .{ .base = .install_bin, .sub_path = "" } });
    install_session.addDirectoryArg(.{ .relative = .{ .base = .install_prefix, .sub_path = "share/xde" } });
    install_session.addFileArg(b.path("session/xde-session"));
    install_session.addFileArg(b.path("session/xde.desktop"));
    install_session.stdio = .inherit;
    install_session.step.dependOn(b.getInstallStep());

    const xsession_step = b.step("makeXSession", "Build and install the XDE login session (sudo)");
    xsession_step.dependOn(&install_session.step);

    const install_system = b.addSystemCommand(&.{ "sudo", "--", "sh" });
    install_system.addFileArg(b.path("session/install.sh"));
    install_system.addArg("--no-session");
    install_system.addDirectoryArg(.{ .relative = .{ .base = .install_bin, .sub_path = "" } });
    install_system.addDirectoryArg(.{ .relative = .{ .base = .install_prefix, .sub_path = "share/xde" } });
    install_system.stdio = .inherit;
    install_system.step.dependOn(b.getInstallStep());

    const install_system_step = b.step("install-system", "Build and install XDE binaries and data without overwriting session files (sudo)");
    install_system_step.dependOn(&install_system.step);
}
