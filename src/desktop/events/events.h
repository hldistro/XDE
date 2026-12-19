#ifndef DESKTOP_EVENTS_H
#define DESKTOP_EVENTS_H

#include "../core/desktop.h"

void Events_Dispatch(DesktopState* d, const xcb_generic_event_t* ev);

#endif
