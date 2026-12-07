#ifndef LAB5_CLI_H
#define LAB5_CLI_H

#include "contracts.h"

typedef int (*SwitchImplementation)(Contracts *contracts, void *context);

int run_commands(Contracts *contracts, SwitchImplementation switch_implementation,
                 void *context);

#endif
