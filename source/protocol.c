#include "protocol.h"

#include "json.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool copy_object_string(const char *json, const JsonDocument *document, int object,
                               const char *key, char *output, size_t output_size)
{
    int index = json_object_get(json, document, object, key);
    if (index < 0 || document->tokens[index].type != JSON_STRING)
        return false;
    return json_copy_string(json, &document->tokens[index], output, output_size);
}

static bool copy_object_value(const char *json, const JsonDocument *document, int object,
                              const char *key, char *output, size_t output_size)
{
    int index = json_object_get(json, document, object, key);
    if (index < 0)
        return false;
    return json_copy_value(json, &document->tokens[index], output, output_size);
}

static unsigned long object_ulong(const char *json, const JsonDocument *document, int object,
                                  const char *key)
{
    char value[32];
    if (!copy_object_value(json, document, object, key, value, sizeof(value)))
        return 0;
    return strtoul(value, NULL, 10);
}

static void parse_session_status(const char *json, const JsonDocument *document, int object,
                                 char *status, size_t status_size)
{
    int session = json_object_get(json, document, object, "session");
    snprintf(status, status_size, "%s", "idle");
    if (session >= 0 && !json_is_null(json, &document->tokens[session]) &&
        document->tokens[session].type == JSON_OBJECT)
        copy_object_string(json, document, session, "status", status, status_size);
}

static int compare_thread_updated_desc(const void *left, const void *right)
{
    const T3ThreadShell *a = left;
    const T3ThreadShell *b = right;
    return strcmp(b->updated_at, a->updated_at);
}

int t3_parse_shell(const char *json, T3ShellSnapshot *snapshot)
{
    JsonDocument document;
    int threads;
    int available;
    if (!json || !snapshot)
        return -1;
    memset(snapshot, 0, sizeof(*snapshot));
    if (json_parse(json, &document) < 0)
        return -2;
    if (document.count == 0 || document.tokens[0].type != JSON_OBJECT) {
        json_free(&document);
        return -3;
    }

    snapshot->snapshot_sequence = object_ulong(json, &document, 0, "snapshotSequence");
    threads = json_object_get(json, &document, 0, "threads");
    if (threads < 0 || document.tokens[threads].type != JSON_ARRAY) {
        json_free(&document);
        return -4;
    }
    available = document.tokens[threads].size;
    for (int i = 0; i < available && snapshot->count < T3_MAX_THREADS; i++) {
        int object = json_array_get(&document, threads, i);
        T3ThreadShell *thread;
        int archived;
        int pending_approval;
        int pending_input;
        if (object < 0 || document.tokens[object].type != JSON_OBJECT)
            continue;
        archived = json_object_get(json, &document, object, "archivedAt");
        if (archived >= 0 && !json_is_null(json, &document.tokens[archived]))
            continue;

        thread = &snapshot->threads[snapshot->count];
        if (!copy_object_string(json, &document, object, "id", thread->id,
                                sizeof(thread->id)))
            continue;
        if (!copy_object_string(json, &document, object, "title", thread->title,
                                sizeof(thread->title)))
            snprintf(thread->title, sizeof(thread->title), "%s", "Untitled thread");
        if (!copy_object_string(json, &document, object, "runtimeMode", thread->runtime_mode,
                                sizeof(thread->runtime_mode)))
            snprintf(thread->runtime_mode, sizeof(thread->runtime_mode), "%s", "full-access");
        if (!copy_object_string(json, &document, object, "interactionMode",
                                thread->interaction_mode, sizeof(thread->interaction_mode)))
            snprintf(thread->interaction_mode, sizeof(thread->interaction_mode), "%s", "default");
        copy_object_string(json, &document, object, "updatedAt", thread->updated_at,
                           sizeof(thread->updated_at));
        parse_session_status(json, &document, object, thread->status, sizeof(thread->status));
        pending_approval = json_object_get(json, &document, object, "hasPendingApprovals");
        pending_input = json_object_get(json, &document, object, "hasPendingUserInput");
        thread->pending =
            (pending_approval >= 0 &&
             json_token_equals(json, &document.tokens[pending_approval], "true")) ||
            (pending_input >= 0 &&
             json_token_equals(json, &document.tokens[pending_input], "true"));
        snapshot->count++;
    }
    qsort(snapshot->threads, (size_t)snapshot->count, sizeof(snapshot->threads[0]),
          compare_thread_updated_desc);
    json_free(&document);
    return 0;
}

int t3_parse_thread(const char *json, T3ThreadSnapshot *snapshot)
{
    JsonDocument document;
    int thread;
    int messages;
    int available;
    int first;
    if (!json || !snapshot)
        return -1;
    memset(snapshot, 0, sizeof(*snapshot));
    if (json_parse(json, &document) < 0)
        return -2;
    if (document.count == 0 || document.tokens[0].type != JSON_OBJECT) {
        json_free(&document);
        return -3;
    }
    snapshot->snapshot_sequence = object_ulong(json, &document, 0, "snapshotSequence");
    thread = json_object_get(json, &document, 0, "thread");
    if (thread < 0 || document.tokens[thread].type != JSON_OBJECT) {
        json_free(&document);
        return -4;
    }
    if (!copy_object_string(json, &document, thread, "id", snapshot->id,
                            sizeof(snapshot->id))) {
        json_free(&document);
        return -5;
    }
    if (!copy_object_string(json, &document, thread, "title", snapshot->title,
                            sizeof(snapshot->title)))
        snprintf(snapshot->title, sizeof(snapshot->title), "%s", "Untitled thread");
    if (!copy_object_string(json, &document, thread, "runtimeMode", snapshot->runtime_mode,
                            sizeof(snapshot->runtime_mode)))
        snprintf(snapshot->runtime_mode, sizeof(snapshot->runtime_mode), "%s", "full-access");
    if (!copy_object_string(json, &document, thread, "interactionMode",
                            snapshot->interaction_mode, sizeof(snapshot->interaction_mode)))
        snprintf(snapshot->interaction_mode, sizeof(snapshot->interaction_mode), "%s", "default");
    parse_session_status(json, &document, thread, snapshot->status, sizeof(snapshot->status));

    messages = json_object_get(json, &document, thread, "messages");
    if (messages < 0 || document.tokens[messages].type != JSON_ARRAY) {
        json_free(&document);
        return 0;
    }
    available = document.tokens[messages].size;
    first = available > T3_MAX_MESSAGES ? available - T3_MAX_MESSAGES : 0;
    for (int i = first; i < available && snapshot->message_count < T3_MAX_MESSAGES; i++) {
        int object = json_array_get(&document, messages, i);
        T3Message *message;
        int streaming;
        if (object < 0 || document.tokens[object].type != JSON_OBJECT)
            continue;
        message = &snapshot->messages[snapshot->message_count];
        if (!copy_object_string(json, &document, object, "role", message->role,
                                sizeof(message->role)))
            continue;
        copy_object_string(json, &document, object, "text", message->text,
                           sizeof(message->text));
        streaming = json_object_get(json, &document, object, "streaming");
        message->streaming =
            streaming >= 0 && json_token_equals(json, &document.tokens[streaming], "true");
        snapshot->message_count++;
    }
    json_free(&document);
    return 0;
}

int t3_parse_access_token(const char *json, char *token, size_t token_size)
{
    JsonDocument document;
    int index;
    int result = -1;
    if (!json || !token || token_size == 0)
        return -1;
    token[0] = '\0';
    if (json_parse(json, &document) < 0)
        return -2;
    index = json_object_get(json, &document, 0, "access_token");
    if (index >= 0 && document.tokens[index].type == JSON_STRING &&
        json_copy_string(json, &document.tokens[index], token, token_size) && token[0])
        result = 0;
    json_free(&document);
    return result;
}

static const char *skip_json_string_value(const char *cursor)
{
    if (!cursor || *cursor != '"')
        return NULL;
    cursor++;
    while (*cursor) {
        if (*cursor == '\\') {
            cursor++;
            if (!*cursor)
                return NULL;
            cursor++;
        } else if (*cursor == '"') {
            return cursor + 1;
        } else {
            cursor++;
        }
    }
    return NULL;
}

static const char *skip_json_value(const char *cursor)
{
    int depth = 0;
    while (*cursor && isspace((unsigned char)*cursor))
        cursor++;
    if (*cursor == '"')
        return skip_json_string_value(cursor);
    if (*cursor == '{' || *cursor == '[') {
        depth = 1;
        cursor++;
        while (*cursor && depth) {
            if (*cursor == '"') {
                cursor = skip_json_string_value(cursor);
                if (!cursor)
                    return NULL;
                continue;
            }
            if (*cursor == '{' || *cursor == '[')
                depth++;
            else if (*cursor == '}' || *cursor == ']')
                depth--;
            cursor++;
        }
        return depth == 0 ? cursor : NULL;
    }
    while (*cursor && *cursor != ',' && *cursor != '}' && *cursor != ']')
        cursor++;
    return cursor;
}

static bool is_large_unused_thread_key(const char *start, size_t length)
{
    static const char *keys[] = {
        "activities",
        "attachments",
        "checkpoints",
        "proposedPlans"
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (strlen(keys[i]) == length && !memcmp(start, keys[i], length))
            return true;
    }
    return false;
}

size_t t3_prune_thread_json(char *json)
{
    const char *read = json;
    char *write = json;
    if (!json)
        return 0;
    while (*read) {
        if (*read == '"') {
            const char *string_end = skip_json_string_value(read);
            const char *colon;
            if (!string_end)
                break;
            colon = string_end;
            while (*colon && isspace((unsigned char)*colon))
                colon++;
            if (*colon == ':' && is_large_unused_thread_key(
                                     read + 1, (size_t)(string_end - read - 2))) {
                size_t prefix_length = (size_t)(colon - read + 1);
                const char *value = colon + 1;
                const char *value_end;
                memmove(write, read, prefix_length);
                write += prefix_length;
                while (*value && isspace((unsigned char)*value))
                    *write++ = *value++;
                value_end = skip_json_value(value);
                if (!value_end)
                    break;
                *write++ = '[';
                *write++ = ']';
                read = value_end;
                continue;
            }
            while (read < string_end)
                *write++ = *read++;
            continue;
        }
        *write++ = *read++;
    }
    while (*read)
        *write++ = *read++;
    *write = '\0';
    return (size_t)(write - json);
}

static int from_hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void percent_decode(char *value)
{
    char *read = value;
    char *write = value;
    while (*read) {
        if (*read == '%' && from_hex(read[1]) >= 0 && from_hex(read[2]) >= 0) {
            *write++ = (char)((from_hex(read[1]) << 4) | from_hex(read[2]));
            read += 3;
        } else {
            *write++ = *read++ == '+' ? ' ' : read[-1];
        }
    }
    *write = '\0';
}

int t3_parse_pairing_url(const char *input, T3Pairing *pairing)
{
    const char *start;
    const char *scheme;
    const char *token_marker;
    const char *authority_end;
    size_t server_length;
    if (!input || !pairing)
        return -1;
    memset(pairing, 0, sizeof(*pairing));
    while (isspace((unsigned char)*input))
        input++;
    start = input;
    scheme = strstr(start, "://");
    if (!scheme)
        return -2;
    if ((size_t)(scheme - start) != 4 || strncmp(start, "http", 4) != 0)
        return -3;
    authority_end = strchr(scheme + 3, '/');
    if (!authority_end)
        authority_end = strpbrk(scheme + 3, "?#");
    if (!authority_end)
        authority_end = start + strlen(start);
    server_length = (size_t)(authority_end - start);
    if (server_length == 0 || server_length >= sizeof(pairing->server))
        return -4;
    memcpy(pairing->server, start, server_length);
    pairing->server[server_length] = '\0';

    token_marker = strstr(start, "#token=");
    if (!token_marker)
        token_marker = strstr(start, "?token=");
    if (!token_marker)
        token_marker = strstr(start, "&token=");
    if (token_marker) {
        const char *value = token_marker + 7;
        size_t length = strcspn(value, "&# \r\n");
        if (length >= sizeof(pairing->token))
            return -5;
        memcpy(pairing->token, value, length);
        pairing->token[length] = '\0';
        percent_decode(pairing->token);
    }
    return 0;
}

size_t t3_json_escape(char *output, size_t output_size, const char *input)
{
    size_t out = 0;
    if (!output || output_size == 0)
        return 0;
    if (!input) {
        output[0] = '\0';
        return 0;
    }
    while (*input) {
        unsigned char c = (unsigned char)*input++;
        const char *escape = NULL;
        char unicode[7];
        size_t length;
        if (c == '"') escape = "\\\"";
        else if (c == '\\') escape = "\\\\";
        else if (c == '\b') escape = "\\b";
        else if (c == '\f') escape = "\\f";
        else if (c == '\n') escape = "\\n";
        else if (c == '\r') escape = "\\r";
        else if (c == '\t') escape = "\\t";
        else if (c < 32) {
            snprintf(unicode, sizeof(unicode), "\\u%04x", c);
            escape = unicode;
        }
        if (escape) {
            length = strlen(escape);
            if (out + length >= output_size)
                break;
            memcpy(output + out, escape, length);
            out += length;
        } else {
            if (out + 1 >= output_size)
                break;
            output[out++] = (char)c;
        }
    }
    output[out] = '\0';
    return out;
}

int t3_build_turn_json(char *output, size_t output_size, const T3ThreadSnapshot *thread,
                       const char *text, const char *command_id, const char *message_id,
                       const char *created_at)
{
    char escaped[T3_MESSAGE_TEXT_SIZE * 2];
    int written;
    if (!output || !thread || !text || !command_id || !message_id || !created_at)
        return -1;
    t3_json_escape(escaped, sizeof(escaped), text);
    written = snprintf(
        output, output_size,
        "{\"type\":\"thread.turn.start\",\"commandId\":\"%s\",\"threadId\":\"%s\","
        "\"message\":{\"messageId\":\"%s\",\"role\":\"user\",\"text\":\"%s\","
        "\"attachments\":[]},\"runtimeMode\":\"%s\",\"interactionMode\":\"%s\","
        "\"createdAt\":\"%s\"}",
        command_id, thread->id, message_id, escaped, thread->runtime_mode,
        thread->interaction_mode, created_at);
    if (written < 0 || (size_t)written >= output_size)
        return -2;
    return written;
}
