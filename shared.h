#ifndef SHARED_H
#define SHARED_H

#include <stddef.h>

#define INPUT_SIZE 65536

#define STATUS_PENDING 0
#define STATUS_SUCCESS 1
#define STATUS_INPUT_ERROR 2
#define STATUS_OUTPUT_ERROR 3
#define STATUS_READ_ERROR 4
#define STATUS_INTERNAL_ERROR 5

typedef struct {
    int status;
    int error_line;
    size_t input_length;
    char input[INPUT_SIZE];
} SharedData;

#endif