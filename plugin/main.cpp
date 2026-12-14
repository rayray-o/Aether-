
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>

static const char* STATUS_FILE = "/data/Aether/plugin.status";

static void writeStatus(const char* message) {
    FILE* file = fopen(STATUS_FILE, "w");

    if (!file)
        return;

    fprintf(file, "AETHER_PRX\n%s\n", message);
    fclose(file);
}

extern "C" int module_start(size_t args, const void* argp) {
    (void)args;
    (void)argp;

    writeStatus("LOADED");

    return 0;
}

extern "C" int module_stop(size_t args, const void* argp) {
    (void)args;
    (void)argp;

    writeStatus("STOPPED");

    return 0;
}
