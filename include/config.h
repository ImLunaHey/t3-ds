#ifndef T3DS_CONFIG_H
#define T3DS_CONFIG_H

#include "protocol.h"

#include <stdbool.h>

typedef struct {
    char server[T3_SERVER_SIZE];
    char bearer[T3_TOKEN_SIZE];
    char pairing_token[T3_TOKEN_SIZE];
} AppConfig;

bool config_storage_init(void);
bool config_load(AppConfig *config);
bool config_save(const AppConfig *config);
bool config_remove(void);

#endif

