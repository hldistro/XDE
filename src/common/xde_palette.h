#ifndef XDE_PALETTE_H
#define XDE_PALETTE_H

/* Dark theme, in the order of the swatches in dark-palette-10.svg.
 * Packed RGB is shared by the X11 window manager and the SDL clients. */
enum {
    XDE_DARK_BACKGROUND = 0x101115,
    XDE_DARK_SURFACE    = 0x22262D,
    XDE_DARK_RAISED     = 0x2D333D,
    XDE_DARK_SELECTION  = 0x4C5A6A,
    XDE_DARK_BORDER     = 0x414A57,
    XDE_DARK_TEXT       = 0xF0F4F8,
    XDE_DARK_MUTED      = 0x8F9BAA,
    XDE_DARK_ACCENT     = 0x009C99,
    XDE_DARK_ON_ACCENT  = 0xFFFFFF,
    XDE_DARK_DANGER     = 0xBA4640
};

#define XDE_RED(rgb)   (((rgb) >> 16) & 0xff)
#define XDE_GREEN(rgb) (((rgb) >> 8) & 0xff)
#define XDE_BLUE(rgb)  ((rgb) & 0xff)
#define XDE_RGB(rgb)   XDE_RED(rgb), XDE_GREEN(rgb), XDE_BLUE(rgb)

#endif
