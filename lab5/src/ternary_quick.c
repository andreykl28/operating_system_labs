#include "contracts.h"
#include "format_number.h"

#include <errno.h>

char *translation(long number)
{
    return format_number(number, 3);
}

static int partition(int *values, int left, int right)
{
    int pivot = values[left + (right - left) / 2];
    int i = left - 1;
    int j = right + 1;

    for (;;) {
        do { ++i; } while (values[i] < pivot);
        do { --j; } while (values[j] > pivot);
        if (i >= j) return j;

        int temporary = values[i];
        values[i] = values[j];
        values[j] = temporary;
    }
}

static void quicksort(int *values, int left, int right)
{
    while (left < right) {
        int boundary = partition(values, left, right);
        /* Recurse into the smaller half to bound stack depth. */
        if (boundary - left + 1 < right - boundary) {
            quicksort(values, left, boundary);
            left = boundary + 1;
        } else {
            quicksort(values, boundary + 1, right);
            right = boundary;
        }
    }
}

int *Sort(int *array)
{
    if (array == NULL || array[0] < 0) {
        errno = EINVAL;
        return NULL;
    }

    quicksort(array + 1, 0, array[0] - 1);
    return array;
}
