#ifndef LAB5_CONTRACTS_H
#define LAB5_CONTRACTS_H


char *translation(long number);


int *Sort(int *array);

typedef char *(*Translation)(long);
typedef int *(*SortArray)(int *);

typedef struct {
    Translation translation;
    SortArray sort;
} Contracts;

#endif
