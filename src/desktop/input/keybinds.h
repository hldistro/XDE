#ifndef DESKTOP_INPUT_KEYBINDS_H
#define DESKTOP_INPUT_KEYBINDS_H

#include "../core/desktop.h"

/* Grab all configured keybindings on the root window. */
void Keybinds_GrabAll(DesktopState* d);

/* Reload keybinding overrides from ~/.config/xde/keybinds.conf and re-grab. */
void Keybinds_Reload(DesktopState* d);

/* Handle a key press event: dispatch to bound action or Alt-Tab. */
void Keybinds_HandleKeyPress(DesktopState* d, const xcb_key_press_event_t* ev);

/* Handle a key release event. */
void Keybinds_HandleKeyRelease(DesktopState* d, const xcb_key_release_event_t* ev);

/* Cancel an active Alt-Tab switcher. */
void Keybinds_CancelAltTab(DesktopState* d);

#endif
