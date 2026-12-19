#ifndef WIDGET_SWITCH_H
#define WIDGET_SWITCH_H

#include "../ui_common.h"

typedef struct {
    bool checked;
    bool initialized;
    bool active;
    bool rowActive;
    float toggleProgress;
    float hoverProgress;
    float pressProgress;
} SwitchState;

bool Switch(Clay_ElementId id, SwitchState* state, UiMouseState mouse);

#endif
