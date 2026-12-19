#include "ui/settings/settings_app.h"

/* Application entry point: initialize, run the main loop, then clean up. */
int main(void) {
    App_Init();
    while (App_Update()) {
    }
    App_Cleanup();
    return 0;
}
