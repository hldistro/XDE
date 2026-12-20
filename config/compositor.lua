

config = {
	vsync = true,
	target_fps = 120,
	default_opacity = 1.0,
	corner_radius = 10,
	border_width = 0,

	animations = {
		window_open = { enabled = true, duration = 240, easing = "smooth_out" },
		window_close = { enabled = true, duration = 190, easing = "smooth_close" },
		window_minimize = { enabled = true, duration = 240, easing = "smooth_close" },
		window_unminimize = { enabled = true, duration = 260, easing = "smooth_out" },
		taskbar_open = { enabled = true, duration = 250, easing = "smooth_out" },
		taskbar_close = { enabled = true, duration = 190, easing = "smooth_close" },
		notification_open = { enabled = true, duration = 270, easing = "smooth_out" },
		notification_close = { enabled = true, duration = 200, easing = "smooth_close" },
		workspace_switch = { enabled = true, duration = 280, easing = "smooth" },
		geometry_change = { enabled = true, duration = 250, easing = "smooth_out" },
	},

	blur = {
		enabled = true,
		method = "box",
		iterations = 3,
		offset = 2.00,
		radius = 10,
		deviation = 6.00,
		passes = 2,
		downsample = 1,
	},

	rules = {
		
		{ match_title = "Panelbar", is_dock = true, taskbar_slide = true, corner_radius = 12, blur = true },
		{ match_title = "Volume", is_dock = true, taskbar_slide = true, corner_radius = 12, blur = true },
		{ match_title = "Network", is_dock = true, taskbar_slide = true, corner_radius = 12, blur = true },
		{ match_title = "Language", is_dock = true, taskbar_slide = true, corner_radius = 6, blur = true },
		{ match_title = "TaskbarMenu", is_dock = true, taskbar_slide = true, corner_radius = 10, blur = true },
		{ match_title = "WidgetPopup", is_dock = true, taskbar_slide = true, corner_radius = 12, blur = true },
		{ match_title = "Clipboard", is_dock = true, taskbar_slide = true, corner_radius = 18, blur = true },
		{ match_title = "Task Switcher", is_dock = true, corner_radius = 12, blur = true },
		{ match_title = "Spotlight", is_dock = true, corner_radius = 14, blur = true },
		{ match_title = "DesktopMenu", is_dock = true, corner_radius = 10, blur = true },
		{ match_class = "xde-desktop", corner_radius = 0, blur = false },
		{ match_class = "xde-notifyd", is_dock = true, corner_radius = 0, blur = false },
		{ match_class = "xde-screenshot", is_dock = true, taskbar_slide = false, corner_radius = 0, blur = false },
		{ match_class = "xde-blur-showcase", match_title = "Blur Showcase", corner_radius = 14, blur = false },
		{ match_title = "Settings", corner_radius = 12 },

		
		{ match_class = "kitty", opacity = 0.94, blur = true, corner_radius = 10 },
		{ match_class = "Alacritty", opacity = 0.8, blur = true, corner_radius = 10 },
	},
}

return config
