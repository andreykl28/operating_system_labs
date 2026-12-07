#include "cli.h"

#include <stddef.h>

int main(void)
{
    Contracts contracts = { .translation = translation, .sort = Sort };
    return run_commands(&contracts, NULL, NULL);
}
