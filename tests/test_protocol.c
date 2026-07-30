#include "protocol.h"
#include "http.h"
#include "client.h"

#include <assert.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static void test_pairing_url(void)
{
    T3Pairing pairing;
    assert(t3_parse_pairing_url(
               "http://192.168.1.20:3773/pair#token=one%2Ftwo%2Bthree", &pairing) == 0);
    assert(strcmp(pairing.server, "http://192.168.1.20:3773") == 0);
    assert(strcmp(pairing.token, "one/two+three") == 0);
    assert(t3_parse_pairing_url("https://example.com/pair#token=nope", &pairing) == -3);
}

static void test_shell(void)
{
    const char *json =
        "{\"snapshotSequence\":9,\"threads\":["
        "{\"id\":\"old\",\"title\":\"Old\",\"runtimeMode\":\"full-access\","
        "\"interactionMode\":\"default\",\"updatedAt\":\"2026-01-01T00:00:00Z\","
        "\"archivedAt\":null,\"session\":null,\"hasPendingApprovals\":false,"
        "\"hasPendingUserInput\":false},"
        "{\"id\":\"new\",\"title\":\"New & shiny\",\"runtimeMode\":\"approval-required\","
        "\"interactionMode\":\"plan\",\"updatedAt\":\"2026-07-30T12:00:00Z\","
        "\"archivedAt\":null,\"session\":{\"status\":\"running\"},"
        "\"hasPendingApprovals\":true,\"hasPendingUserInput\":false},"
        "{\"id\":\"archived\",\"title\":\"Gone\",\"runtimeMode\":\"full-access\","
        "\"interactionMode\":\"default\",\"updatedAt\":\"2026-08-01T00:00:00Z\","
        "\"archivedAt\":\"2026-08-01T00:00:00Z\",\"session\":null,"
        "\"hasPendingApprovals\":false,\"hasPendingUserInput\":false}]}";
    T3ShellSnapshot shell;
    assert(t3_parse_shell(json, &shell) == 0);
    assert(shell.snapshot_sequence == 9);
    assert(shell.count == 2);
    assert(strcmp(shell.threads[0].id, "new") == 0);
    assert(strcmp(shell.threads[0].status, "running") == 0);
    assert(shell.threads[0].pending);
}

static void test_thread(void)
{
    const char *json =
        "{\"snapshotSequence\":12,\"thread\":{\"id\":\"thread-1\",\"title\":\"Fix JSON\","
        "\"runtimeMode\":\"full-access\",\"interactionMode\":\"default\","
        "\"session\":{\"status\":\"ready\"},\"messages\":["
        "{\"role\":\"user\",\"text\":\"hello\\nworld\",\"streaming\":false},"
        "{\"role\":\"assistant\",\"text\":\"Use \\\"JSON\\\" \\\\ safely\",\"streaming\":true}]}}";
    T3ThreadSnapshot thread;
    char body[4096];
    assert(t3_parse_thread(json, &thread) == 0);
    assert(thread.message_count == 2);
    assert(strcmp(thread.messages[0].text, "hello\nworld") == 0);
    assert(strcmp(thread.messages[1].text, "Use \"JSON\" \\ safely") == 0);
    assert(thread.messages[1].streaming);
    assert(t3_build_turn_json(body, sizeof(body), &thread, "reply \"now\"\nplease",
                              "command", "message", "2026-07-30T12:00:00.000Z") > 0);
    assert(strstr(body, "\"text\":\"reply \\\"now\\\"\\nplease\"") != NULL);
}

static void test_thread_pruning(void)
{
    char json[] =
        "{\"snapshotSequence\":12,\"thread\":{\"id\":\"thread-1\",\"title\":\"Large\","
        "\"runtimeMode\":\"full-access\",\"interactionMode\":\"default\","
        "\"messages\":[{\"role\":\"user\",\"text\":\"keep me\",\"streaming\":false,"
        "\"attachments\":[{\"name\":\"discard me\"}]}],"
        "\"proposedPlans\":[{\"large\":{\"nested\":[1,2,3]}}],"
        "\"activities\":[{\"payload\":{\"quoted\":\"[not structure]\"}}],"
        "\"checkpoints\":[{\"files\":[{\"path\":\"discard\"}]}],"
        "\"session\":{\"status\":\"ready\"}}}";
    T3ThreadSnapshot thread;
    size_t original_length = strlen(json);
    size_t pruned_length = t3_prune_thread_json(json);
    assert(pruned_length < original_length);
    assert(strstr(json, "\"attachments\":[]") != NULL);
    assert(strstr(json, "\"activities\":[]") != NULL);
    assert(strstr(json, "discard me") == NULL);
    assert(t3_parse_thread(json, &thread) == 0);
    assert(thread.message_count == 1);
    assert(strcmp(thread.messages[0].text, "keep me") == 0);
    assert(strcmp(thread.status, "ready") == 0);
}

static void test_access_token(void)
{
    char token[T3_TOKEN_SIZE];
    assert(t3_parse_access_token("{\"access_token\":\"abc.def\",\"token_type\":\"Bearer\"}",
                                 token, sizeof(token)) == 0);
    assert(strcmp(token, "abc.def") == 0);
}

static void test_http_helpers(void)
{
    HttpEndpoint endpoint;
    char chunked[] = "5\r\nhello\r\n6;ext=x\r\n world\r\n0\r\n\r\n";
    size_t length = 0;
    assert(http_parse_endpoint("http://192.168.1.20:3773", &endpoint) == 0);
    assert(strcmp(endpoint.host, "192.168.1.20") == 0);
    assert(endpoint.port == 3773);
    assert(http_parse_endpoint("https://192.168.1.20", &endpoint) == -2);
    assert(http_decode_chunked(chunked, strlen(chunked), &length) == 0);
    assert(length == 11);
    assert(strcmp(chunked, "hello world") == 0);
}

static void test_http_request(void)
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address;
    socklen_t address_length = sizeof(address);
    pid_t child;
    assert(listener >= 0);
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    assert(bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0);
    assert(listen(listener, 1) == 0);
    assert(getsockname(listener, (struct sockaddr *)&address, &address_length) == 0);

    child = fork();
    assert(child >= 0);
    if (child == 0) {
        char request[4096];
        const char response[] =
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
            "Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
            "8\r\n{\"ok\":1}\r\n0\r\n\r\n";
        int connection = accept(listener, NULL, NULL);
        ssize_t received;
        if (connection < 0)
            _exit(2);
        received = recv(connection, request, sizeof(request) - 1, 0);
        if (received <= 0)
            _exit(3);
        request[received] = '\0';
        if (!strstr(request, "POST /test HTTP/1.1\r\n") ||
            !strstr(request, "Authorization: Bearer secret\r\n") ||
            !strstr(request, "Content-Type: application/json\r\n") ||
            !strstr(request, "\r\n\r\n{\"hello\":true}"))
            _exit(4);
        if (send(connection, response, sizeof(response) - 1, 0) < 0)
            _exit(5);
        close(connection);
        close(listener);
        _exit(0);
    }

    HttpEndpoint endpoint = {"127.0.0.1", ntohs(address.sin_port)};
    HttpResponse response;
    char error[128];
    int status;
    assert(http_request(&endpoint, "POST", "/test", "secret", "application/json",
                        "{\"hello\":true}", &response, error, sizeof(error)) == 0);
    assert(response.status == 200);
    assert(strcmp(response.body, "{\"ok\":1}") == 0);
    http_response_free(&response);
    close(listener);
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static int send_mock_bytes(int connection, const char *data, size_t length)
{
    size_t sent = 0;
    while (sent < length) {
        ssize_t result = send(connection, data + sent, length - sent, 0);
        if (result <= 0)
            return -1;
        sent += (size_t)result;
    }
    return 0;
}

static int send_mock_response(int connection, int status, const char *body)
{
    char headers[256];
    size_t body_length = strlen(body);
    int header_length = snprintf(headers, sizeof(headers),
                                 "HTTP/1.1 %d OK\r\nContent-Type: application/json\r\n"
                                 "Content-Length: %lu\r\nConnection: close\r\n\r\n",
                                 status, (unsigned long)body_length);
    if (header_length < 0 || (size_t)header_length >= sizeof(headers))
        return -1;
    if (send_mock_bytes(connection, headers, (size_t)header_length) < 0)
        return -1;
    return send_mock_bytes(connection, body, body_length);
}

static void run_mock_t3_server(int listener)
{
    static const char *responses[] = {
        "{\"access_token\":\"mock.access.token\",\"token_type\":\"Bearer\"}",
        "{\"snapshotSequence\":21,\"threads\":[{\"id\":\"thread-1\","
        "\"title\":\"Emulator verification\",\"runtimeMode\":\"full-access\","
        "\"interactionMode\":\"default\",\"updatedAt\":\"2026-07-30T12:00:00Z\","
        "\"archivedAt\":null,\"session\":{\"status\":\"ready\"},"
        "\"hasPendingApprovals\":false,\"hasPendingUserInput\":false}]}",
        "{\"snapshotSequence\":22,\"thread\":{\"id\":\"thread-1\","
        "\"title\":\"Emulator verification\",\"runtimeMode\":\"full-access\","
        "\"interactionMode\":\"default\",\"session\":{\"status\":\"ready\"},"
        "\"messages\":[{\"role\":\"user\",\"text\":\"Does it work?\","
        "\"streaming\":false},{\"role\":\"assistant\",\"text\":\"Yes.\","
        "\"streaming\":false}]}}",
        "{\"accepted\":true}"
    };
    for (int index = 0; index < 4; index++) {
        char request[8192];
        char *large_thread = NULL;
        const char *response_body = responses[index];
        int connection = accept(listener, NULL, NULL);
        ssize_t received;
        if (connection < 0)
            _exit(20 + index);
        received = recv(connection, request, sizeof(request) - 1, 0);
        if (received <= 0)
            _exit(30 + index);
        request[received] = '\0';
        if (index == 0 &&
            (!strstr(request, "POST /oauth/token HTTP/1.1\r\n") ||
             !strstr(request, "Content-Type: application/x-www-form-urlencoded\r\n") ||
             !strstr(request, "subject_token=pair%20token")))
            _exit(40);
        if (index == 1 &&
            (!strstr(request, "GET /api/orchestration/shell HTTP/1.1\r\n") ||
             !strstr(request, "Authorization: Bearer mock.access.token\r\n")))
            _exit(41);
        if (index == 2 &&
            (!strstr(request, "GET /api/orchestration/threads/thread-1 HTTP/1.1\r\n") ||
             !strstr(request, "Authorization: Bearer mock.access.token\r\n")))
            _exit(42);
        if (index == 3 &&
            (!strstr(request, "POST /api/orchestration/dispatch HTTP/1.1\r\n") ||
             !strstr(request, "Authorization: Bearer mock.access.token\r\n") ||
             !strstr(request, "\"threadId\":\"thread-1\"") ||
             !strstr(request, "\"text\":\"Reply from the DS\"")))
            _exit(43);
        if (index == 2) {
            static const char prefix[] =
                "{\"snapshotSequence\":22,\"thread\":{\"id\":\"thread-1\","
                "\"title\":\"Emulator verification\",\"runtimeMode\":\"full-access\","
                "\"interactionMode\":\"default\",\"messages\":["
                "{\"role\":\"user\",\"text\":\"Does it work?\",\"streaming\":false},"
                "{\"role\":\"assistant\",\"text\":\"Yes.\",\"streaming\":false}],"
                "\"activities\":[{\"payload\":{\"large\":\"";
            static const char suffix[] =
                "\"}}],\"proposedPlans\":[],\"checkpoints\":[],"
                "\"session\":{\"status\":\"ready\"}}}";
            const size_t filler_length = 900 * 1024;
            size_t length = sizeof(prefix) - 1 + filler_length + sizeof(suffix);
            large_thread = malloc(length);
            if (!large_thread)
                _exit(52);
            memcpy(large_thread, prefix, sizeof(prefix) - 1);
            memset(large_thread + sizeof(prefix) - 1, 'a', filler_length);
            memcpy(large_thread + sizeof(prefix) - 1 + filler_length, suffix, sizeof(suffix));
            response_body = large_thread;
        }
        if (send_mock_response(connection, index == 3 ? 202 : 200, response_body) < 0)
            _exit(50 + index);
        free(large_thread);
        close(connection);
    }
    close(listener);
    _exit(0);
}

static void test_t3_client_flow(void)
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address;
    socklen_t address_length = sizeof(address);
    char server[64];
    T3Client client;
    T3ShellSnapshot shell;
    T3ThreadSnapshot thread;
    pid_t child;
    int status;

    assert(listener >= 0);
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    assert(bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0);
    assert(listen(listener, 4) == 0);
    assert(getsockname(listener, (struct sockaddr *)&address, &address_length) == 0);

    child = fork();
    assert(child >= 0);
    if (child == 0)
        run_mock_t3_server(listener);

    snprintf(server, sizeof(server), "http://127.0.0.1:%u", ntohs(address.sin_port));
    assert(t3_client_init(&client, server, NULL) == 0);
    assert(t3_client_exchange_pairing(&client, "pair token") == 0);
    assert(strcmp(client.bearer, "mock.access.token") == 0);
    assert(t3_client_load_shell(&client, &shell) == 0);
    assert(shell.count == 1);
    assert(strcmp(shell.threads[0].title, "Emulator verification") == 0);
    assert(t3_client_load_thread(&client, shell.threads[0].id, &thread) == 0);
    assert(thread.message_count == 2);
    assert(strcmp(thread.messages[1].text, "Yes.") == 0);
    assert(t3_client_send_reply(&client, &thread, "Reply from the DS", "command-1",
                                "message-1", "2026-07-30T12:30:00.000Z") == 0);

    close(listener);
    assert(waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(void)
{
    test_pairing_url();
    test_shell();
    test_thread();
    test_thread_pruning();
    test_access_token();
    test_http_helpers();
    test_http_request();
    test_t3_client_flow();
    puts("protocol and client tests passed");
    return 0;
}
