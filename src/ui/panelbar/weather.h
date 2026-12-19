#pragma once
#include <stdbool.h>

typedef struct {
    bool available, loading, needs_city;
    int temperature, code;
    char city[80];
} Weather;

void Weather_Refresh(void);
const Weather *Weather_Get(void);
