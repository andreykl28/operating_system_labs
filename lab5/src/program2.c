#include "cli.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const libraries[] = { "liblab5_binary.so", "liblab5_ternary.so" };

typedef struct {
    size_t active;
    void *handle;
} LoadedLibrary;

static int close_library(void *handle)
{
    if (dlclose(handle) == 0) return 0;
    const char *error = dlerror();
    fprintf(stderr, "dlclose: %s\n", error != NULL ? error : "unknown error");
    return -1;
}

static int resolve_function(void *handle, const char *name, void *function_pointer)
{
    dlerror();
    void *symbol = dlsym(handle, name);
    const char *error = dlerror();
    if (error != NULL || symbol == NULL) {
        fprintf(stderr, "dlsym %s: %s\n", name, error != NULL ? error : "null address");
        return -1;
    }

    /* Copy the POSIX symbol address into the function pointer on Linux. */
    _Static_assert(sizeof(Translation) == sizeof(void *), "incompatible function pointer size");
    _Static_assert(sizeof(SortArray) == sizeof(void *), "incompatible function pointer size");
    memcpy(function_pointer, &symbol, sizeof(symbol));
    return 0;
}

static void *load_library(size_t index, Contracts *contracts)
{
    void *handle = dlopen(libraries[index], RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        const char *error = dlerror();
        fprintf(stderr, "dlopen %s: %s\n", libraries[index], error != NULL ? error : "unknown error");
        return NULL;
    }

    if (resolve_function(handle, "translation", &contracts->translation) == -1 ||
        resolve_function(handle, "Sort", &contracts->sort) == -1) {
        close_library(handle);
        return NULL;
    }
    return handle;
}

static int switch_library(Contracts *contracts, void *context)
{
    LoadedLibrary *current = context;
    size_t next = 1 - current->active;
    Contracts next_contracts;
    void *next_handle = load_library(next, &next_contracts);
    if (next_handle == NULL) return -1;

    void *previous = current->handle;
    *current = (LoadedLibrary){ .active = next, .handle = next_handle };
    *contracts = next_contracts;
    fprintf(stderr, "Loaded %s\n", libraries[next]);
    return close_library(previous);
}

int main(void)
{
    Contracts contracts;
    LoadedLibrary current = { .active = 0, .handle = load_library(0, &contracts) };
    if (current.handle == NULL) return EXIT_FAILURE;

    fprintf(stderr, "Loaded %s\n", libraries[current.active]);
    int status = run_commands(&contracts, switch_library, &current);
    if (close_library(current.handle) == -1) return EXIT_FAILURE;
    return status;
}
