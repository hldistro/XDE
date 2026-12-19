#ifndef WIDGET_BUTTON_H
#define WIDGET_BUTTON_H

#include "../ui_common.h"

typedef enum {
    BUTTON_VARIANT_OUTLINE = 0,
    BUTTON_VARIANT_SURFACE,
    BUTTON_VARIANT_DARK,
    BUTTON_VARIANT_COUNT
} ButtonVariant;

typedef struct {
    bool active;
    float hoverProgress;
    float pressProgress;
} ButtonState;

bool Button(Clay_ElementId id, Clay_String label, ButtonVariant variant, ButtonState* state, UiMouseState mouse);

#endif
