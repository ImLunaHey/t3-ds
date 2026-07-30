#include "http.h"

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ARM9
#include <nds.h>
#include <dswifi9.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#define closesocket close
#endif

#define HTTP_INITIAL_CAPACITY 8192
#define HTTP_HEADER_LIMIT 8192

static void set_error(char *error, size_t error_size, const char *message)
{
    if (error && error_size)
        snprintf(error, error_size, "%s", message);
}

int http_parse_endpoint(const char *base_url, HttpEndpoint *endpoint)
{
    const char *authority;
    const char *end;
    const char *colon;
    size_t host_length;
    unsigned long port = 80;
    if (!base_url || !endpoint)
        return -1;
    memset(endpoint, 0, sizeof(*endpoint));
    if (strncmp(base_url, "http://", 7) != 0)
        return -2;
    authority = base_url + 7;
    end = strpbrk(authority, "/?#");
    if (!end)
        end = authority + strlen(authority);
    colon = NULL;
    for (const char *cursor = authority; cursor < end; cursor++) {
        if (*cursor == ':')
            colon = cursor;
    }
    if (colon) {
        char *port_end;
        port = strtoul(colon + 1, &port_end, 10);
        if (port_end != end || port == 0 || port > 65535)
            return -3;
        host_length = (size_t)(colon - authority);
    } else {
        host_length = (size_t)(end - authority);
    }
    if (host_length == 0 || host_length >= sizeof(endpoint->host))
        return -4;
    memcpy(endpoint->host, authority, host_length);
    endpoint->host[host_length] = '\0';
    endpoint->port = (unsigned short)port;
    return 0;
}

static int connect_socket(const HttpEndpoint *endpoint, char *error, size_t error_size)
{
    struct hostent *host;
    struct sockaddr_in address;
    struct timeval timeout;
    int socket_fd;

    socket_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (socket_fd < 0) {
        set_error(error, error_size, "Could not create socket");
        return -1;
    }
    timeout.tv_sec = 15;
    timeout.tv_usec = 0;
    setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(socket_fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(endpoint->port);
    address.sin_addr.s_addr = inet_addr(endpoint->host);
    if (address.sin_addr.s_addr == INADDR_NONE) {
        host = gethostbyname(endpoint->host);
        if (!host || !host->h_addr_list || !host->h_addr_list[0]) {
            closesocket(socket_fd);
            set_error(error, error_size, "DNS lookup failed");
            return -1;
        }
        memcpy(&address.sin_addr.s_addr, host->h_addr_list[0],
               sizeof(address.sin_addr.s_addr));
    }
    if (connect(socket_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        closesocket(socket_fd);
        set_error(error, error_size, "Could not connect to T3 server");
        return -1;
    }
    return socket_fd;
}

static int send_all(int socket_fd, const char *data, size_t length)
{
    size_t sent = 0;
    while (sent < length) {
        int result = send(socket_fd, data + sent, length - sent, 0);
        if (result < 0 && errno == EINTR)
            continue;
        if (result <= 0)
            return -1;
        sent += (size_t)result;
    }
    return 0;
}

static int ascii_case_equal(const char *left, const char *right, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (tolower((unsigned char)left[i]) != tolower((unsigned char)right[i]))
            return 0;
    }
    return 1;
}

static const char *header_value(const char *headers, size_t headers_length, const char *name)
{
    size_t name_length = strlen(name);
    const char *cursor = headers;
    const char *end = headers + headers_length;
    while (cursor < end) {
        const char *line_end = strstr(cursor, "\r\n");
        if (!line_end || line_end > end)
            line_end = end;
        if ((size_t)(line_end - cursor) > name_length &&
            ascii_case_equal(cursor, name, name_length) && cursor[name_length] == ':') {
            const char *value = cursor + name_length + 1;
            while (value < line_end && (*value == ' ' || *value == '\t'))
                value++;
            return value;
        }
        if (line_end == end)
            break;
        cursor = line_end + 2;
    }
    return NULL;
}

int http_decode_chunked(char *body, size_t input_length, size_t *output_length)
{
    size_t read_position = 0;
    size_t write_position = 0;
    if (!body || !output_length)
        return -1;
    while (read_position < input_length) {
        size_t line_start = read_position;
        size_t chunk_size = 0;
        int digits = 0;
        while (read_position + 1 < input_length &&
               !(body[read_position] == '\r' && body[read_position + 1] == '\n')) {
            int value;
            char c = body[read_position++];
            if (c == ';') {
                while (read_position + 1 < input_length &&
                       !(body[read_position] == '\r' && body[read_position + 1] == '\n'))
                    read_position++;
                break;
            }
            if (c >= '0' && c <= '9') value = c - '0';
            else if (c >= 'a' && c <= 'f') value = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') value = c - 'A' + 10;
            else return -2;
            if (chunk_size > (SIZE_MAX >> 4))
                return -3;
            chunk_size = (chunk_size << 4) | (size_t)value;
            digits++;
        }
        if (!digits || read_position + 1 >= input_length ||
            body[read_position] != '\r' || body[read_position + 1] != '\n')
            return -4;
        (void)line_start;
        read_position += 2;
        if (chunk_size == 0) {
            body[write_position] = '\0';
            *output_length = write_position;
            return 0;
        }
        if (read_position + chunk_size + 2 > input_length)
            return -5;
        memmove(body + write_position, body + read_position, chunk_size);
        write_position += chunk_size;
        read_position += chunk_size;
        if (body[read_position] != '\r' || body[read_position + 1] != '\n')
            return -6;
        read_position += 2;
    }
    return -7;
}

int http_request_with_limit(const HttpEndpoint *endpoint, const char *method, const char *path,
                            const char *bearer, const char *content_type, const char *body,
                            size_t max_body, HttpResponse *response, char *error,
                            size_t error_size)
{
    char *request;
    size_t request_capacity;
    int request_length;
    int socket_fd;
    char *raw = NULL;
    size_t raw_capacity = HTTP_INITIAL_CAPACITY;
    size_t raw_length = 0;
    char *header_end;
    size_t header_length;
    size_t body_length;
    char *response_body;
    const char *transfer_encoding;
    const char *content_encoding;
    bool is_chunked;

    if (!endpoint || !method || !path || !response || max_body == 0 ||
        max_body > SIZE_MAX - HTTP_HEADER_LIMIT)
        return -1;
    memset(response, 0, sizeof(*response));
    if (!body)
        body = "";
    request_capacity = strlen(method) + strlen(path) + strlen(endpoint->host) +
                       strlen(body) + (bearer ? strlen(bearer) : 0) + 512;
    request = malloc(request_capacity);
    if (!request) {
        set_error(error, error_size, "Out of memory");
        return -1;
    }
    request_length = snprintf(
        request, request_capacity,
        "%s %s HTTP/1.1\r\nHost: %s:%u\r\nUser-Agent: T3CodeDS/0.1\r\n"
        "Accept: application/json\r\nAccept-Encoding: identity\r\nConnection: close\r\n"
        "%s%s%s%s%s%sContent-Length: %lu\r\n\r\n%s",
        method, path, endpoint->host, endpoint->port,
        bearer && bearer[0] ? "Authorization: Bearer " : "",
        bearer && bearer[0] ? bearer : "",
        bearer && bearer[0] ? "\r\n" : "",
        content_type && content_type[0] ? "Content-Type: " : "",
        content_type && content_type[0] ? content_type : "",
        content_type && content_type[0] ? "\r\n" : "",
        (unsigned long)strlen(body), body);
    if (request_length < 0 || (size_t)request_length >= request_capacity) {
        free(request);
        set_error(error, error_size, "HTTP request too large");
        return -1;
    }
    socket_fd = connect_socket(endpoint, error, error_size);
    if (socket_fd < 0) {
        free(request);
        return -1;
    }
    if (send_all(socket_fd, request, (size_t)request_length) < 0) {
        free(request);
        closesocket(socket_fd);
        set_error(error, error_size, "Failed to send HTTP request");
        return -1;
    }
    free(request);

    raw = malloc(raw_capacity + 1);
    if (!raw) {
        closesocket(socket_fd);
        set_error(error, error_size, "Out of memory");
        return -1;
    }
    for (;;) {
        int received;
        if (raw_length == raw_capacity) {
            size_t next_capacity = raw_capacity * 2;
            size_t capacity_limit = max_body + HTTP_HEADER_LIMIT;
            char *next;
            if (raw_capacity >= capacity_limit) {
                free(raw);
                closesocket(socket_fd);
                set_error(error, error_size, "T3 response is too large for DS memory");
                return -1;
            }
            if (next_capacity > capacity_limit)
                next_capacity = capacity_limit;
            next = realloc(raw, next_capacity + 1);
            if (!next) {
                free(raw);
                closesocket(socket_fd);
                set_error(error, error_size, "Out of memory");
                return -1;
            }
            raw = next;
            raw_capacity = next_capacity;
        }
        received = recv(socket_fd, raw + raw_length, raw_capacity - raw_length, 0);
        if (received < 0 && errno == EINTR)
            continue;
        if (received < 0) {
            free(raw);
            closesocket(socket_fd);
            set_error(error, error_size, "Timed out reading T3 response");
            return -1;
        }
        if (received == 0)
            break;
        raw_length += (size_t)received;
    }
    closesocket(socket_fd);
    raw[raw_length] = '\0';
    header_end = strstr(raw, "\r\n\r\n");
    if (!header_end || (size_t)(header_end - raw) > HTTP_HEADER_LIMIT) {
        free(raw);
        set_error(error, error_size, "Invalid HTTP response");
        return -1;
    }
    header_length = (size_t)(header_end - raw) + 4;
    if (sscanf(raw, "HTTP/%*u.%*u %d", &response->status) != 1) {
        free(raw);
        set_error(error, error_size, "Invalid HTTP status");
        return -1;
    }
    content_encoding = header_value(raw, header_length, "Content-Encoding");
    if (content_encoding && !ascii_case_equal(content_encoding, "identity", 8) &&
        strncmp(content_encoding, "\r\n", 2) != 0) {
        free(raw);
        set_error(error, error_size, "Compressed HTTP response is unsupported");
        return -1;
    }
    transfer_encoding = header_value(raw, header_length, "Transfer-Encoding");
    is_chunked = transfer_encoding &&
                 ascii_case_equal(transfer_encoding, "chunked", strlen("chunked"));
    body_length = raw_length - header_length;
    response_body = raw + header_length;
    memmove(raw, response_body, body_length);
    raw[body_length] = '\0';
    if (is_chunked) {
        size_t decoded_length;
        if (http_decode_chunked(raw, body_length, &decoded_length) < 0) {
            free(raw);
            set_error(error, error_size, "Invalid chunked HTTP response");
            return -1;
        }
        body_length = decoded_length;
    }
    response->body = raw;
    response->body_length = body_length;
    return 0;
}

int http_request(const HttpEndpoint *endpoint, const char *method, const char *path,
                 const char *bearer, const char *content_type, const char *body,
                 HttpResponse *response, char *error, size_t error_size)
{
    return http_request_with_limit(endpoint, method, path, bearer, content_type, body,
                                   HTTP_MAX_BODY, response, error, error_size);
}

void http_response_free(HttpResponse *response)
{
    if (!response)
        return;
    free(response->body);
    response->body = NULL;
    response->body_length = 0;
    response->status = 0;
}

size_t http_url_encode(char *output, size_t output_size, const char *input)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t out = 0;
    if (!output || output_size == 0)
        return 0;
    while (input && *input) {
        unsigned char c = (unsigned char)*input++;
        bool safe = isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) {
            if (out + 1 >= output_size)
                break;
            output[out++] = (char)c;
        } else {
            if (out + 3 >= output_size)
                break;
            output[out++] = '%';
            output[out++] = hex[c >> 4];
            output[out++] = hex[c & 15];
        }
    }
    output[out] = '\0';
    return out;
}
