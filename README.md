<p align="center">
  <img src="./banner.gif" width="900">
</p>

<h2 align="center">XDE - A Plug-n-Play desktop environment</h2>

___

### What is it made for?

First off, the project was created because I don't like any DE or OS. We just have no Plug-N-Play distros you can use out of the box. ~70% of Linux distros are just Debian-based builds with GNOME/KDE and pre-installed software. It doesn't make for a good out-of-the-box experience, it just gives you a construction kit. That's why I made XDE.

### But we have KDE, why we must use it?

KDE is a good desktop environment, and yeah, you don't have to use XDE. KDE is a good base, and there are projects using this base right, but there are also a lot of projects that get it wrong. KDE still doesn't offer a good enough Plug-N-Play experience, but it's good for other use cases.

### What's XDE built with?

XDE is built with:

The C programming language (C11 standard).

[Clay (C LAYout)](https://github.com/nicbarker/clay) - For all UI layouts in the DE.

[SDL3 (Simple DirectMedia Layer 3)](https://github.com/libsdl-org/SDL) - For rendering, window management and input handling.

[SDL3_ttf](https://github.com/libsdl-org/SDL_ttf) - For font rendering.

[SDL3_image](https://github.com/libsdl-org/SDL_image) - For loading images and SVG icons.

[HXS (Humanized X Server)](https://github.com/hldistro/HXS) and [XCB](https://xcb.freedesktop.org/) - For interacting with the X11 server and managing windows.

[Cairo](https://www.cairographics.org/), [Pango](https://pango.gnome.org/) and [librsvg](https://gitlab.gnome.org/GNOME/librsvg) - For graphics, text and SVG rendering in the window manager.

[OpenGL](https://www.opengl.org/) and GLX - For compositor rendering.

[Lua](https://www.lua.org/) - For compositor configuration.

[cJSON](https://github.com/DaveGamble/cJSON) - For parsing JSON data.

[D-Bus](https://www.freedesktop.org/wiki/Software/dbus/) - For desktop notifications and inter-process communication.

[GLib](https://gitlab.gnome.org/GNOME/glib) and [libcurl](https://curl.se/libcurl/) - For network-related features, including weather data.

[Zig](https://ziglang.org/) - For the build system.

### How to build XDE 

Fast way if you had already installed zig compiler:
```bash
git clone git@github.com:hldistro/XDE.git
cd XDE
zig build makeXSession
```