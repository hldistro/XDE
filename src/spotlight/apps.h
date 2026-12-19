#ifndef SPOTLIGHT_APPS_H
#define SPOTLIGHT_APPS_H

#include <stdbool.h>
#include <stddef.h>

#define SPOTLIGHT_MAX_APPS 1024
#define SPOTLIGHT_MAX_RESULTS 7

typedef enum { SPOTLIGHT_ITEM_APP = 0, SPOTLIGHT_ITEM_CMD = 1, SPOTLIGHT_ITEM_CALC = 2 } SpotlightItemKind;

typedef struct {
    char name[128];
    char comment[192];
    char execCmd[512];
    char desktopPath[768];
    char icon[256];
    bool terminal;
} SpotlightApp;

typedef struct {
    SpotlightApp* apps;
    int count;
    int capacity;
} SpotlightCatalog;

typedef struct {
    SpotlightItemKind kind;
    char title[160];
    char subtitle[192];
    char badge[32];
    char execCmd[512];
    char desktopPath[768];
    char icon[256];
    bool terminal;
    int score;
} SpotlightResult;

void Spotlight_LoadCatalog(SpotlightCatalog* cat);
void Spotlight_FreeCatalog(SpotlightCatalog* cat);

int Spotlight_Query(const SpotlightCatalog* cat, const char* query, bool showDefaultOnEmpty,
                    SpotlightResult* outResults, int maxResults);

void Spotlight_LaunchResult(const SpotlightResult* res);

#endif
