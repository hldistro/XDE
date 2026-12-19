#ifndef XDE_COMMON_SYSTEM_THEME_H
#define XDE_COMMON_SYSTEM_THEME_H

#include <stdbool.h>
#include <stddef.h>

/* Return the GTK theme name for the given dark/light theme. */
const char* XdeSystemTheme_GetGtkThemeName(bool darkTheme);

/* Write the xsettingsd config path to out. */
void XdeSystemTheme_GetXsettingsdConfigPath(char* out, size_t outSize);

/* Check whether a command exists in PATH. */
bool XdeSystemTheme_HasCommand(const char* cmd);

/* Ensure xsettingsd portal configuration exists. */
void XdeSystemTheme_EnsurePortalConfig(void);

/* Write theme configuration files for the given dark/light theme. */
void XdeSystemTheme_WriteConfigs(bool darkTheme);

/* Apply the theme asynchronously (GTK, Qt, xsettingsd). */
void XdeSystemTheme_ApplyAsync(bool darkTheme);

#endif
