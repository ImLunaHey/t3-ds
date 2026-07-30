#include "client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int expect_json(T3Client *client, HttpResponse *response)
{
    client->last_status = response->status;
    if (response->status >= 200 && response->status < 300)
        return 0;
    if (response->status == 401)
        snprintf(client->error, sizeof(client->error), "%s", "Pairing expired or unauthorized");
    else if (response->status == 403)
        snprintf(client->error, sizeof(client->error), "%s", "Token lacks T3 thread permission");
    else if (response->status == 404)
        snprintf(client->error, sizeof(client->error), "%s", "T3 route or thread not found");
    else
        snprintf(client->error, sizeof(client->error), "T3 returned HTTP %d", response->status);
    return -1;
}

int t3_client_init(T3Client *client, const char *server, const char *bearer)
{
    int result;
    if (!client)
        return -1;
    memset(client, 0, sizeof(*client));
    result = http_parse_endpoint(server, &client->endpoint);
    if (result < 0) {
        snprintf(client->error, sizeof(client->error), "%s", "Server must be an http:// LAN URL");
        return result;
    }
    if (bearer)
        snprintf(client->bearer, sizeof(client->bearer), "%s", bearer);
    return 0;
}

int t3_client_exchange_pairing(T3Client *client, const char *pairing_token)
{
    char *encoded;
    char *form;
    size_t encoded_size;
    size_t form_size;
    HttpResponse response;
    int result;
    if (!client || !pairing_token || !pairing_token[0])
        return -1;
    encoded_size = strlen(pairing_token) * 3 + 1;
    encoded = malloc(encoded_size);
    form_size = encoded_size + 512;
    form = malloc(form_size);
    if (!encoded || !form) {
        free(encoded);
        free(form);
        snprintf(client->error, sizeof(client->error), "%s", "Out of memory");
        return -1;
    }
    http_url_encode(encoded, encoded_size, pairing_token);
    snprintf(
        form, form_size,
        "grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Atoken-exchange"
        "&subject_token=%s"
        "&subject_token_type=urn%%3At3%%3Aparams%%3Aoauth%%3Atoken-type%%3Aenvironment-bootstrap"
        "&requested_token_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Atoken-type%%3Aaccess_token"
        "&scope=orchestration%%3Aread%%20orchestration%%3Aoperate"
        "&client_label=T3%%20Code%%20DS&client_device_type=mobile&client_os=Nintendo%%203DS",
        encoded);
    result = http_request(&client->endpoint, "POST", "/oauth/token", NULL,
                          "application/x-www-form-urlencoded", form, &response,
                          client->error, sizeof(client->error));
    free(encoded);
    free(form);
    if (result < 0)
        return result;
    if (expect_json(client, &response) < 0) {
        http_response_free(&response);
        return -1;
    }
    result = t3_parse_access_token(response.body, client->bearer, sizeof(client->bearer));
    http_response_free(&response);
    if (result < 0)
        snprintf(client->error, sizeof(client->error), "%s", "T3 token response was invalid");
    return result;
}

int t3_client_load_shell(T3Client *client, T3ShellSnapshot *snapshot)
{
    HttpResponse response;
    int result = http_request(&client->endpoint, "GET", "/api/orchestration/shell",
                              client->bearer, NULL, NULL, &response, client->error,
                              sizeof(client->error));
    if (result < 0)
        return result;
    if (expect_json(client, &response) < 0) {
        http_response_free(&response);
        return -1;
    }
    result = t3_parse_shell(response.body, snapshot);
    http_response_free(&response);
    if (result < 0)
        snprintf(client->error, sizeof(client->error), "%s", "Could not parse T3 thread list");
    return result;
}

int t3_client_load_thread(T3Client *client, const char *thread_id,
                          T3ThreadSnapshot *snapshot)
{
    char encoded[T3_ID_SIZE * 3];
    char path[320];
    HttpResponse response;
    int result;
    http_url_encode(encoded, sizeof(encoded), thread_id);
    snprintf(path, sizeof(path), "/api/orchestration/threads/%s", encoded);
    result = http_request_with_limit(&client->endpoint, "GET", path, client->bearer, NULL,
                                     NULL, HTTP_MAX_THREAD_BODY, &response, client->error,
                                     sizeof(client->error));
    if (result < 0)
        return result;
    if (expect_json(client, &response) < 0) {
        http_response_free(&response);
        return -1;
    }
    response.body_length = t3_prune_thread_json(response.body);
    result = t3_parse_thread(response.body, snapshot);
    http_response_free(&response);
    if (result < 0)
        snprintf(client->error, sizeof(client->error), "%s", "Could not parse T3 thread");
    return result;
}

int t3_client_send_reply(T3Client *client, const T3ThreadSnapshot *thread, const char *text,
                         const char *command_id, const char *message_id,
                         const char *created_at)
{
    char body[4096];
    HttpResponse response;
    int result = t3_build_turn_json(body, sizeof(body), thread, text, command_id,
                                    message_id, created_at);
    if (result < 0) {
        snprintf(client->error, sizeof(client->error), "%s", "Reply is too long");
        return result;
    }
    result = http_request(&client->endpoint, "POST", "/api/orchestration/dispatch",
                          client->bearer, "application/json", body, &response,
                          client->error, sizeof(client->error));
    if (result < 0)
        return result;
    result = expect_json(client, &response);
    http_response_free(&response);
    return result;
}
