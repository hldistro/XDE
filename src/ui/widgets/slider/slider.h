#ifndef WIDGET_SLIDER_H
#define WIDGET_SLIDER_H

#include "../ui_common.h"

typedef struct {
    float value;
    bool dragging;
    float hoverProgress;
    float dragProgress;
} SliderState;

bool Slider(Clay_ElementId id, float width, SliderState* state, UiMouseState mouse);

#endif
