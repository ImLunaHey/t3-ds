#include "config.h"

#include <fat.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define CONFIG_DIRECTORY "/t3ds"
#define CONFIG_PATH CONFIG_DIRECTORY "/config.ini"

static bool storage_ready;

bool config_storage_init(void)
{
    storage_ready = fatInitDefault();
    if (storage_ready)
        mkdir(CONFIG_DIRECTORY, 0777);
    return storage_ready;
}

static void trim_line(char *value)
{
    size_t length = strlen(value);
    while (length && (value[length - 1] == '\n' || value[length - 1] == '\r' ||
                      value[length - 1] == ' ' || value[length - 1] == '\t'))
        value[--length] = '\0';
}

bool config_load(AppConfig *config)
{
    FILE *file;
    char line[1800];
    if (!config)
        return false;
    memset(config, 0, sizeof(*config));
    if (!storage_ready)
        return false;
    file = fopen(CONFIG_PATH, "r");
    if (!file)
        return false;
    while (fgets(line, sizeof(line), file)) {
        char *equals;
        trim_line(line);
        if (!line[0] || line[0] == '#')
            continue;
        equals = strchr(line, '=');
        if (!equals)
            continue;
        *equals++ = '\0';
        if (strcmp(line, "server") == 0)
            snprintf(config->server, sizeof(config->server), "%s", equals);
        else if (strcmp(line, "bearer") == 0)
            snprintf(config->bearer, sizeof(config->bearer), "%s", equals);
        else if (strcmp(line, "pairing_token") == 0)
            snprintf(config->pairing_token, sizeof(config->pairing_token), "%s", equals);
    }
    fclose(file);
    return config->server[0] != '\0';
}

bool config_save(const AppConfig *config)
{
    FILE *file;
    if (!storage_ready || !config)
        return false;
    file = fopen(CONFIG_PATH, "w");
    if (!file)
        return false;
    fprintf(file,
            "# T3 Code DS configuration\n"
            "# Use plain HTTP to the T3 server on your trusted LAN.\n"
            "server=%s\n"
            "bearer=%s\n",
            config->server, config->bearer);
    fclose(file);
    return true;
}

bool config_remove(void)
{
    if (!storage_ready)
        return false;
    return remove(CONFIG_PATH) == 0;
}
