#ifndef XDE_LINE_BUFFER_H
#define XDE_LINE_BUFFER_H

#include <stdbool.h>

/* A negative length discards an invalid frame until its delimiter. */
static inline bool XdeLineBuffer_Push(char* line, int capacity, int* length, char byte) {
    if (byte == '\n') {
        bool complete = *length > 0;
        if (complete) {
            line[*length] = '\0';
        }
        *length = 0;
        return complete;
    }
    if (*length >= 0) {
        if (*length == capacity - 1 || byte == '\0') {
            *length = -1;
        } else {
            line[(*length)++] = byte;
        }
    }
    return false;
}

#endif
