#ifndef UI_SETTINGS_APP_H
#define UI_SETTINGS_APP_H

#define WIDTH 960
#define HEIGHT 680

#include <stdbool.h>

/* Initialize the settings UI application. */
void App_Init(void);

/* Run one frame of the settings UI. Returns false to quit. */
bool App_Update(void);

/* Clean up UI resources. */
void App_Cleanup(void);
#endif
