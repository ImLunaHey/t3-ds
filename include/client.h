#ifndef T3DS_CLIENT_H
#define T3DS_CLIENT_H

#include "http.h"
#include "protocol.h"

#include <stddef.h>

typedef struct {
    HttpEndpoint endpoint;
    char bearer[T3_TOKEN_SIZE];
    char error[160];
    int last_status;
} T3Client;

int t3_client_init(T3Client *client, const char *server, const char *bearer);
int t3_client_exchange_pairing(T3Client *client, const char *pairing_token);
int t3_client_load_shell(T3Client *client, T3ShellSnapshot *snapshot);
int t3_client_load_thread(T3Client *client, const char *thread_id,
                          T3ThreadSnapshot *snapshot);
int t3_client_send_reply(T3Client *client, const T3ThreadSnapshot *thread, const char *text,
                         const char *command_id, const char *message_id,
                         const char *created_at);

#endif

