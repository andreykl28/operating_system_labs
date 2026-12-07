#ifndef LAB5_FORMAT_NUMBER_H
#define LAB5_FORMAT_NUMBER_H

#include <limits.h>
#include <stdlib.h>

static inline char *format_number(long number, unsigned int base)
{
    char reversed[sizeof(unsigned long) * CHAR_BIT + 1];
    unsigned long magnitude = (unsigned long)number;
    if (number < 0) {
        /* Unsigned subtraction also represents the magnitude of LONG_MIN. */
        magnitude = 0UL - magnitude;
    }

    size_t length = 0;
    do {
        reversed[length++] = (char)('0' + magnitude % base);
        magnitude /= base;
    } while (magnitude != 0);
    if (number < 0) reversed[length++] = '-';

    char *result = malloc(length + 1);
    if (result == NULL) return NULL;
    for (size_t i = 0; i < length; ++i) {
        result[i] = reversed[length - 1 - i];
    }
    result[length] = '\0';
    return result;
}

#endif
