#ifndef LAB5_CONTRACTS_H
#define LAB5_CONTRACTS_H

/* Return a newly allocated string. The caller frees it. */
char *translation(long number);

/* array[0] is the length. Sort array[1..array[0]] in place and return array. */
int *Sort(int *array);

typedef char *(*Translation)(long);
typedef int *(*SortArray)(int *);

typedef struct {
    Translation translation;
    SortArray sort;
} Contracts;

#endif
