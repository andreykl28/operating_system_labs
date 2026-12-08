#include "contracts.h"
#include "format_number.h"

#include <errno.h>

char *translation(long number)
{
    return format_number(number, 2);
}

int *Sort(int *array)
{
    if (array == NULL || array[0] < 0) {
        errno = EINVAL;
        return NULL;
    }

    int *values = array + 1;
    for (int end = array[0]; end > 1; --end) {
        int swapped = 0;
        for (int i = 1; i < end; ++i) {
            if (values[i - 1] > values[i]) {
                int previous = values[i - 1];
                values[i - 1] = values[i];
                values[i] = previous;
                swapped = 1;
            }
        }
        if (!swapped) break;
    }
    return array;
}
