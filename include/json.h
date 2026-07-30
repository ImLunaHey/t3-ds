#ifndef T3DS_JSON_H
#define T3DS_JSON_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    JSON_UNDEFINED = 0,
    JSON_OBJECT,
    JSON_ARRAY,
    JSON_STRING,
    JSON_PRIMITIVE
} JsonType;

typedef struct {
    JsonType type;
    int start;
    int end;
    int size;
    int parent;
} JsonToken;

typedef struct {
    JsonToken *tokens;
    int count;
} JsonDocument;

int json_parse(const char *json, JsonDocument *document);
void json_free(JsonDocument *document);

int json_object_get(const char *json, const JsonDocument *document, int object_index,
                    const char *key);
int json_array_get(const JsonDocument *document, int array_index, int element_index);
int json_skip(const JsonDocument *document, int token_index);
bool json_token_equals(const char *json, const JsonToken *token, const char *value);
bool json_copy_string(const char *json, const JsonToken *token, char *output, size_t output_size);
bool json_copy_value(const char *json, const JsonToken *token, char *output, size_t output_size);
bool json_is_null(const char *json, const JsonToken *token);

#endif

