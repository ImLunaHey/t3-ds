/*
 * Small allocation-bounded JSON tokenizer inspired by jsmn
 * (https://github.com/zserge/jsmn, MIT). It deliberately builds only a token
 * tree; T3-specific interpretation lives in protocol.c.
 */
#include "json.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define JSON_INITIAL_TOKENS 256
#define JSON_MAX_TOKENS 16384

typedef struct {
    unsigned int position;
    int next_token;
    int parent;
} JsonParser;

static JsonToken *allocate_token(JsonParser *parser, JsonToken *tokens, int capacity)
{
    JsonToken *token;
    if (parser->next_token >= capacity)
        return NULL;
    token = &tokens[parser->next_token++];
    token->type = JSON_UNDEFINED;
    token->start = -1;
    token->end = -1;
    token->size = 0;
    token->parent = -1;
    return token;
}

static void fill_token(JsonToken *token, JsonType type, int start, int end)
{
    token->type = type;
    token->start = start;
    token->end = end;
    token->size = 0;
}

static int parse_primitive(JsonParser *parser, const char *json, size_t length,
                           JsonToken *tokens, int capacity)
{
    unsigned int start = parser->position;
    JsonToken *token;

    for (; parser->position < length; parser->position++) {
        char c = json[parser->position];
        if (c == '\t' || c == '\r' || c == '\n' || c == ' ' ||
            c == ',' || c == ']' || c == '}')
            break;
        if ((unsigned char)c < 32 || c == ':' || c == '"') {
            parser->position = start;
            return -2;
        }
    }

    token = allocate_token(parser, tokens, capacity);
    if (!token) {
        parser->position = start;
        return -1;
    }
    fill_token(token, JSON_PRIMITIVE, (int)start, (int)parser->position);
    token->parent = parser->parent;
    parser->position--;
    return 0;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int parse_string(JsonParser *parser, const char *json, size_t length,
                        JsonToken *tokens, int capacity)
{
    unsigned int start = parser->position + 1;
    JsonToken *token;

    parser->position++;
    for (; parser->position < length; parser->position++) {
        char c = json[parser->position];
        if (c == '"') {
            token = allocate_token(parser, tokens, capacity);
            if (!token) {
                parser->position = start - 1;
                return -1;
            }
            fill_token(token, JSON_STRING, (int)start, (int)parser->position);
            token->parent = parser->parent;
            return 0;
        }
        if (c == '\\') {
            parser->position++;
            if (parser->position >= length)
                break;
            c = json[parser->position];
            if (c == 'u') {
                int i;
                for (i = 0; i < 4; i++) {
                    parser->position++;
                    if (parser->position >= length ||
                        hex_value(json[parser->position]) < 0) {
                        parser->position = start - 1;
                        return -2;
                    }
                }
            } else if (!strchr("\"/\\bfnrt", c)) {
                parser->position = start - 1;
                return -2;
            }
        } else if ((unsigned char)c < 32) {
            parser->position = start - 1;
            return -2;
        }
    }

    parser->position = start - 1;
    return -2;
}

static int parse_with_capacity(const char *json, JsonToken *tokens, int capacity)
{
    JsonParser parser = {0, 0, -1};
    size_t length = strlen(json);

    for (; parser.position < length; parser.position++) {
        char c = json[parser.position];
        JsonToken *token;
        int i;
        int result;

        switch (c) {
        case '{':
        case '[':
            token = allocate_token(&parser, tokens, capacity);
            if (!token)
                return -1;
            if (parser.parent >= 0)
                tokens[parser.parent].size++;
            token->type = c == '{' ? JSON_OBJECT : JSON_ARRAY;
            token->start = (int)parser.position;
            token->parent = parser.parent;
            parser.parent = parser.next_token - 1;
            break;
        case '}':
        case ']':
            for (i = parser.next_token - 1; i >= 0; i--) {
                token = &tokens[i];
                if (token->start >= 0 && token->end < 0) {
                    if ((token->type == JSON_OBJECT && c == '}') ||
                        (token->type == JSON_ARRAY && c == ']')) {
                        token->end = (int)parser.position + 1;
                        parser.parent = token->parent;
                        break;
                    }
                    return -2;
                }
            }
            if (i < 0)
                return -2;
            break;
        case '"':
            result = parse_string(&parser, json, length, tokens, capacity);
            if (result < 0)
                return result;
            if (parser.parent >= 0)
                tokens[parser.parent].size++;
            break;
        case '\t':
        case '\r':
        case '\n':
        case ' ':
        case ':':
        case ',':
            break;
        default:
            result = parse_primitive(&parser, json, length, tokens, capacity);
            if (result < 0)
                return result;
            if (parser.parent >= 0)
                tokens[parser.parent].size++;
            break;
        }
    }

    for (int i = parser.next_token - 1; i >= 0; i--) {
        if (tokens[i].start >= 0 && tokens[i].end < 0)
            return -2;
    }
    return parser.next_token;
}

int json_parse(const char *json, JsonDocument *document)
{
    int capacity = JSON_INITIAL_TOKENS;
    if (!json || !document)
        return -2;
    document->tokens = NULL;
    document->count = 0;

    while (capacity <= JSON_MAX_TOKENS) {
        JsonToken *tokens = calloc((size_t)capacity, sizeof(*tokens));
        int result;
        if (!tokens)
            return -3;
        result = parse_with_capacity(json, tokens, capacity);
        if (result >= 0) {
            document->tokens = tokens;
            document->count = result;
            return 0;
        }
        free(tokens);
        if (result != -1)
            return result;
        capacity *= 2;
    }
    return -1;
}

void json_free(JsonDocument *document)
{
    if (!document)
        return;
    free(document->tokens);
    document->tokens = NULL;
    document->count = 0;
}

int json_skip(const JsonDocument *document, int token_index)
{
    int index = token_index + 1;
    int end;
    if (!document || token_index < 0 || token_index >= document->count)
        return token_index;
    end = document->tokens[token_index].end;
    while (index < document->count && document->tokens[index].start < end)
        index++;
    return index;
}

bool json_token_equals(const char *json, const JsonToken *token, const char *value)
{
    size_t length;
    if (!json || !token || !value || token->start < 0 || token->end < token->start)
        return false;
    length = strlen(value);
    return (size_t)(token->end - token->start) == length &&
           memcmp(json + token->start, value, length) == 0;
}

int json_object_get(const char *json, const JsonDocument *document, int object_index,
                    const char *key)
{
    int index;
    int end;
    if (!json || !document || object_index < 0 || object_index >= document->count ||
        document->tokens[object_index].type != JSON_OBJECT)
        return -1;
    index = object_index + 1;
    end = document->tokens[object_index].end;
    while (index < document->count && document->tokens[index].start < end) {
        int value_index = index + 1;
        if (document->tokens[index].parent != object_index ||
            document->tokens[index].type != JSON_STRING ||
            value_index >= document->count)
            return -1;
        if (json_token_equals(json, &document->tokens[index], key))
            return value_index;
        index = json_skip(document, value_index);
    }
    return -1;
}

int json_array_get(const JsonDocument *document, int array_index, int element_index)
{
    int index;
    int found = 0;
    int end;
    if (!document || array_index < 0 || array_index >= document->count ||
        document->tokens[array_index].type != JSON_ARRAY || element_index < 0)
        return -1;
    index = array_index + 1;
    end = document->tokens[array_index].end;
    while (index < document->count && document->tokens[index].start < end) {
        if (document->tokens[index].parent == array_index) {
            if (found == element_index)
                return index;
            found++;
        }
        index = json_skip(document, index);
    }
    return -1;
}

static bool append_utf8(uint32_t codepoint, char *output, size_t output_size, size_t *position)
{
    unsigned char bytes[3];
    size_t count;
    if (codepoint <= 0x7f) {
        bytes[0] = (unsigned char)codepoint;
        count = 1;
    } else if (codepoint <= 0x7ff) {
        bytes[0] = (unsigned char)(0xc0 | (codepoint >> 6));
        bytes[1] = (unsigned char)(0x80 | (codepoint & 0x3f));
        count = 2;
    } else {
        bytes[0] = (unsigned char)(0xe0 | (codepoint >> 12));
        bytes[1] = (unsigned char)(0x80 | ((codepoint >> 6) & 0x3f));
        bytes[2] = (unsigned char)(0x80 | (codepoint & 0x3f));
        count = 3;
    }
    if (*position + count >= output_size)
        return false;
    memcpy(output + *position, bytes, count);
    *position += count;
    return true;
}

bool json_copy_string(const char *json, const JsonToken *token, char *output, size_t output_size)
{
    size_t out = 0;
    int i;
    if (!json || !token || !output || output_size == 0 || token->type != JSON_STRING)
        return false;
    for (i = token->start; i < token->end; i++) {
        unsigned char c = (unsigned char)json[i];
        if (c != '\\') {
            if (out + 1 >= output_size)
                break;
            output[out++] = (char)c;
            continue;
        }
        if (++i >= token->end)
            break;
        c = (unsigned char)json[i];
        if (c == 'u' && i + 4 < token->end) {
            uint32_t codepoint = 0;
            for (int j = 0; j < 4; j++)
                codepoint = (codepoint << 4) | (uint32_t)hex_value(json[++i]);
            if (!append_utf8(codepoint, output, output_size, &out))
                break;
        } else {
            char translated = (char)c;
            if (c == 'b') translated = '\b';
            if (c == 'f') translated = '\f';
            if (c == 'n') translated = '\n';
            if (c == 'r') translated = '\r';
            if (c == 't') translated = '\t';
            if (out + 1 >= output_size)
                break;
            output[out++] = translated;
        }
    }
    output[out] = '\0';
    return true;
}

bool json_copy_value(const char *json, const JsonToken *token, char *output, size_t output_size)
{
    size_t length;
    if (!json || !token || !output || output_size == 0)
        return false;
    if (token->type == JSON_STRING)
        return json_copy_string(json, token, output, output_size);
    if (token->start < 0 || token->end < token->start)
        return false;
    length = (size_t)(token->end - token->start);
    if (length >= output_size)
        length = output_size - 1;
    memcpy(output, json + token->start, length);
    output[length] = '\0';
    return true;
}

bool json_is_null(const char *json, const JsonToken *token)
{
    return token && token->type == JSON_PRIMITIVE && json_token_equals(json, token, "null");
}
