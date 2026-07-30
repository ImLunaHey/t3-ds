#ifndef T3DS_HTTP_H
#define T3DS_HTTP_H

#include <stddef.h>

#define HTTP_HOST_SIZE 128
#define HTTP_MAX_BODY (768 * 1024)
#define HTTP_MAX_THREAD_BODY (8 * 1024 * 1024)

typedef struct {
    char host[HTTP_HOST_SIZE];
    unsigned short port;
} HttpEndpoint;

typedef struct {
    int status;
    char *body;
    size_t body_length;
} HttpResponse;

int http_parse_endpoint(const char *base_url, HttpEndpoint *endpoint);
int http_request(const HttpEndpoint *endpoint, const char *method, const char *path,
                 const char *bearer, const char *content_type, const char *body,
                 HttpResponse *response, char *error, size_t error_size);
int http_request_with_limit(const HttpEndpoint *endpoint, const char *method, const char *path,
                            const char *bearer, const char *content_type, const char *body,
                            size_t max_body, HttpResponse *response, char *error,
                            size_t error_size);
void http_response_free(HttpResponse *response);
size_t http_url_encode(char *output, size_t output_size, const char *input);
int http_decode_chunked(char *body, size_t input_length, size_t *output_length);

#endif
