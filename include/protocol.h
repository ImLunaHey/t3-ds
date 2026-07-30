#ifndef T3DS_PROTOCOL_H
#define T3DS_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>

#define T3_MAX_THREADS 64
#define T3_MAX_MESSAGES 24
#define T3_ID_SIZE 80
#define T3_TITLE_SIZE 112
#define T3_MODE_SIZE 32
#define T3_STATUS_SIZE 24
#define T3_TIMESTAMP_SIZE 40
#define T3_MESSAGE_TEXT_SIZE 1536
#define T3_TOKEN_SIZE 1536
#define T3_SERVER_SIZE 192

typedef struct {
    char id[T3_ID_SIZE];
    char title[T3_TITLE_SIZE];
    char runtime_mode[T3_MODE_SIZE];
    char interaction_mode[T3_MODE_SIZE];
    char status[T3_STATUS_SIZE];
    char updated_at[T3_TIMESTAMP_SIZE];
    bool pending;
} T3ThreadShell;

typedef struct {
    T3ThreadShell threads[T3_MAX_THREADS];
    int count;
    unsigned long snapshot_sequence;
} T3ShellSnapshot;

typedef struct {
    char role[12];
    char text[T3_MESSAGE_TEXT_SIZE];
    bool streaming;
} T3Message;

typedef struct {
    char id[T3_ID_SIZE];
    char title[T3_TITLE_SIZE];
    char runtime_mode[T3_MODE_SIZE];
    char interaction_mode[T3_MODE_SIZE];
    char status[T3_STATUS_SIZE];
    T3Message messages[T3_MAX_MESSAGES];
    int message_count;
    unsigned long snapshot_sequence;
} T3ThreadSnapshot;

typedef struct {
    char server[T3_SERVER_SIZE];
    char token[T3_TOKEN_SIZE];
} T3Pairing;

int t3_parse_shell(const char *json, T3ShellSnapshot *snapshot);
int t3_parse_thread(const char *json, T3ThreadSnapshot *snapshot);
int t3_parse_access_token(const char *json, char *token, size_t token_size);
int t3_parse_pairing_url(const char *input, T3Pairing *pairing);
size_t t3_prune_thread_json(char *json);
int t3_build_turn_json(char *output, size_t output_size, const T3ThreadSnapshot *thread,
                       const char *text, const char *command_id, const char *message_id,
                       const char *created_at);
size_t t3_json_escape(char *output, size_t output_size, const char *input);

#endif
