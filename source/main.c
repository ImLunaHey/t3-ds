#include <nds.h>
#include <dswifi9.h>

#include "client.h"
#include "config.h"
#include "protocol.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SCREEN_COLUMNS 32
#define UI_WIDTH 31
#define LIST_ROWS 16
#define HISTORY_ROWS 17
#define MAX_RENDER_LINES 256
#define MAX_COMPOSE 768

typedef enum {
    APP_CONTINUE = 0,
    APP_EXIT,
    APP_RECONFIGURE
} AppAction;

static PrintConsole top_screen;
static PrintConsole bottom_screen;
static AppConfig app_config;
static T3Client t3_client;
static T3ShellSnapshot shell_snapshot;
static T3ThreadSnapshot thread_snapshot;
static char render_lines[MAX_RENDER_LINES][SCREEN_COLUMNS + 1];
static int render_line_count;
static uint32_t random_state;

static void select_top(void)
{
    consoleSelect(&top_screen);
}

static void select_bottom(void)
{
    consoleSelect(&bottom_screen);
}

static void clear_selected(void)
{
    consoleClear();
    iprintf("\x1b[0;0H");
}

static void clear_both(void)
{
    select_top();
    clear_selected();
    select_bottom();
    clear_selected();
}

static void wait_for_release(void)
{
    do {
        swiWaitForVBlank();
        scanKeys();
    } while (keysHeld());
}

static int wait_for_choice(void)
{
    wait_for_release();
    while (pmMainLoop()) {
        swiWaitForVBlank();
        scanKeys();
        int down = keysDown();
        if (down)
            return down;
    }
    return KEY_START;
}

static void print_at(int row, int column, const char *text)
{
    iprintf("\x1b[%d;%dH%s", row, column, text ? text : "");
}

static int print_wrapped_at(const char *text, int row, int column, int width, int max_rows)
{
    char line[SCREEN_COLUMNS + 1];
    int line_length = 0;
    int rows = 0;
    while (text && *text && rows < max_rows) {
        const unsigned char *word = (const unsigned char *)text;
        int word_length = 0;
        while (word[word_length] && word[word_length] != ' ' &&
               word[word_length] != '\n') {
            word_length++;
        }

        if (*text == '\n') {
            line[line_length] = '\0';
            print_at(row + rows++, column, line);
            line_length = 0;
            text++;
            continue;
        }
        if (*text == ' ') {
            if (line_length && line_length < width)
                line[line_length++] = ' ';
            text++;
            continue;
        }
        if (line_length && line_length + word_length > width) {
            while (line_length && line[line_length - 1] == ' ')
                line_length--;
            line[line_length] = '\0';
            print_at(row + rows++, column, line);
            line_length = 0;
            if (rows >= max_rows)
                break;
        }
        while (word_length-- > 0 && line_length < width) {
            unsigned char c = (unsigned char)*text++;
            if (c >= 128) {
                while (((unsigned char)*text & 0xc0) == 0x80)
                    text++;
                c = '?';
            }
            if (c < 32)
                c = ' ';
            line[line_length++] = (char)c;
        }
        if (line_length >= width) {
            line[line_length] = '\0';
            print_at(row + rows++, column, line);
            line_length = 0;
        }
    }
    if (line_length && rows < max_rows) {
        while (line_length && line[line_length - 1] == ' ')
            line_length--;
        line[line_length] = '\0';
        print_at(row + rows++, column, line);
    }
    return rows;
}

static void show_error(const char *title, const char *detail)
{
    select_top();
    clear_selected();
    print_at(0, 1, "\x1b[31m[ ERROR ]\x1b[39m");
    print_at(2, 1, "\x1b[31m");
    print_at(2, 1, title);
    print_at(3, 1, "\x1b[39m------------------------------");
    print_wrapped_at(detail, 5, 1, 30, 14);
}

static bool keyboard_entry(const char *title, const char *hint, char *buffer,
                           size_t buffer_size, bool secret)
{
    size_t length = strlen(buffer);
    bool dirty = true;
    select_bottom();
    clear_selected();
    keyboardShow();
    wait_for_release();
    while (pmMainLoop()) {
        int key;
        swiWaitForVBlank();
        scanKeys();
        int down = keysDown();
        if (down & KEY_B) {
            keyboardHide();
            return false;
        }
        if (down & KEY_START) {
            keyboardHide();
            return false;
        }
        key = keyboardUpdate();
        if (key == DVK_ENTER) {
            keyboardHide();
            return true;
        }
        if (key == DVK_BACKSPACE) {
            if (length)
                buffer[--length] = '\0';
            dirty = true;
        } else if (key > 0 && isprint(key) && length + 1 < buffer_size) {
            buffer[length++] = (char)key;
            buffer[length] = '\0';
            dirty = true;
        }
        if (dirty) {
            select_top();
            clear_selected();
            print_at(0, 1, "\x1b[36mT3 CODE DS\x1b[39m");
            print_at(1, 1, "------------------------------");
            print_at(3, 1, "\x1b[36m");
            print_at(3, 1, title);
            print_at(3, 31, "\x1b[39m");
            print_wrapped_at(hint, 5, 1, 30, 7);
            print_at(13, 1, "\x1b[36mINPUT\x1b[39m");
            if (secret) {
                char count[31];
                snprintf(count, sizeof(count), "%lu characters (hidden)",
                         (unsigned long)length);
                print_at(15, 1, count);
            } else {
                const char *visible = buffer;
                size_t visible_length = strlen(visible);
                if (visible_length > 120)
                    visible += visible_length - 120;
                print_wrapped_at(visible[0] ? visible : "(start typing)", 15, 1, 30, 5);
            }
            print_at(22, 1, "\x1b[36mENTER\x1b[39m confirm   \x1b[36mB\x1b[39m cancel");
            dirty = false;
        }
    }
    keyboardHide();
    return false;
}

static void normalize_server(char *server, size_t server_size)
{
    size_t length;
    if (!strstr(server, "://")) {
        length = strlen(server);
        if (length + 7 >= server_size)
            length = server_size - 8;
        memmove(server + 7, server, length);
        memcpy(server, "http://", 7);
        server[length + 7] = '\0';
    }
    length = strlen(server);
    while (length && server[length - 1] == '/')
        server[--length] = '\0';
}

static bool collect_configuration(AppConfig *config)
{
    T3Pairing pairing;
    char server_or_url[T3_SERVER_SIZE + T3_TOKEN_SIZE];
    memset(config, 0, sizeof(*config));
    memset(server_or_url, 0, sizeof(server_or_url));
    if (!keyboard_entry("T3 server", "Enter the LAN address, for example:\n"
                                     "http://192.168.1.20:3773\n\n"
                                     "A full /pair#token= URL also works.",
                        server_or_url, sizeof(server_or_url), false))
        return false;
    normalize_server(server_or_url, sizeof(server_or_url));
    if (t3_parse_pairing_url(server_or_url, &pairing) == 0) {
        snprintf(config->server, sizeof(config->server), "%s", pairing.server);
        snprintf(config->pairing_token, sizeof(config->pairing_token), "%s", pairing.token);
    } else {
        snprintf(config->server, sizeof(config->server), "%.*s",
                 (int)sizeof(config->server) - 1, server_or_url);
    }
    if (!config->pairing_token[0]) {
        if (!keyboard_entry("Pair this DS",
                            "In T3 Code, create a pairing link/token and enter its token.\n\n"
                            "Leave blank only for --unsafe-no-auth.",
                            config->pairing_token, sizeof(config->pairing_token), true))
            return false;
    }
    return true;
}

static bool connect_wifi(void)
{
    clear_both();
    select_top();
    print_at(0, 1, "\x1b[36mT3 CODE DS\x1b[39m");
    print_at(1, 1, "------------------------------");
    print_at(4, 1, "Connecting to Wi-Fi...");
    select_bottom();
    print_at(9, 3, isDSiMode() ? "Using saved DSi network" :
                                "Using saved DS network");
    print_at(22, 1, "\x1b[36mSTART\x1b[39m Exit");
    if (!Wifi_InitDefault(WFC_CONNECT)) {
        show_error("Wi-Fi failed", "No compatible saved connection was found. On a 3DS, "
                                  "launch this ROM in DSi mode for modern Wi-Fi support.");
        select_bottom();
        clear_selected();
        print_at(22, 1, "\x1b[36mSTART\x1b[39m Exit");
        wait_for_choice();
        return false;
    }
    return true;
}

static bool initialize_client(AppConfig *config)
{
    select_top();
    clear_selected();
    print_at(0, 1, "\x1b[36mT3 CODE DS\x1b[39m");
    print_at(1, 1, "------------------------------");
    print_at(4, 1, "Connecting to T3 Code");
    print_wrapped_at(config->server, 6, 1, 30, 3);
    if (t3_client_init(&t3_client, config->server, config->bearer) < 0) {
        show_error("Invalid server", t3_client.error);
        return false;
    }
    if (!config->bearer[0] && config->pairing_token[0]) {
        print_at(10, 1, "Exchanging pairing token...");
        if (t3_client_exchange_pairing(&t3_client, config->pairing_token) < 0) {
            show_error("Pairing failed", t3_client.error);
            return false;
        }
        snprintf(config->bearer, sizeof(config->bearer), "%s", t3_client.bearer);
        config->pairing_token[0] = '\0';
        config_save(config);
    }
    return true;
}

static void render_brand(void)
{
    select_top();
    clear_selected();
    print_at(0, 1, "\x1b[36mT3 CODE DS\x1b[39m");
    print_at(1, 1, "------------------------------");
    print_at(3, 1, "\x1b[32m* CONNECTED\x1b[39m");
    print_at(6, 1, "\x1b[36mSERVER\x1b[39m");
    print_wrapped_at(app_config.server, 8, 1, 30, 3);
    print_at(13, 1, "Threads and replies run here.");
    print_at(15, 1, "The T3 server stays on your");
    print_at(16, 1, "computer.");
    print_at(21, 1, "Direct LAN connection");
}

static void truncate_for_row(char *output, size_t output_size, const char *input, size_t width)
{
    size_t out = 0;
    while (*input && out < width && out + 1 < output_size) {
        unsigned char c = (unsigned char)*input++;
        if (c < 32)
            c = ' ';
        if (c >= 128) {
            while (((unsigned char)*input & 0xc0) == 0x80)
                input++;
            c = '?';
        }
        output[out++] = (char)c;
    }
    output[out] = '\0';
}

static void render_thread_list(int selected)
{
    int first = 0;
    char title[29];
    char summary[32];
    if (selected >= LIST_ROWS)
        first = selected - LIST_ROWS + 1;
    select_bottom();
    clear_selected();
    print_at(0, 1, "\x1b[36mTHREADS\x1b[39m");
    snprintf(summary, sizeof(summary), "%d total", shell_snapshot.count);
    print_at(0, 23, summary);
    print_at(1, 1, "------------------------------");
    for (int row = 0; row < LIST_ROWS; row++) {
        int index = first + row;
        if (index >= shell_snapshot.count)
            continue;
        truncate_for_row(title, sizeof(title), shell_snapshot.threads[index].title, 27);
        iprintf("\x1b[%d;0H", row + 3);
        iprintf(index == selected ? "\x1b[36m>\x1b[39m" : " ");
        if (shell_snapshot.threads[index].pending)
            iprintf("\x1b[33m!\x1b[39m");
        else if (!strcmp(shell_snapshot.threads[index].status, "running") ||
                 !strcmp(shell_snapshot.threads[index].status, "starting"))
            iprintf("\x1b[32m*\x1b[39m");
        else
            iprintf(".");
        iprintf(" %-27.27s", title);
    }
    print_at(20, 1, "------------------------------");
    print_at(21, 1, "\x1b[36mA\x1b[39m Open     \x1b[36mX\x1b[39m Refresh");
    print_at(22, 1, "\x1b[36mSELECT\x1b[39m Setup");
    print_at(23, 1, "\x1b[36mUP/DN\x1b[39m Move   \x1b[36mSTART\x1b[39m Exit");
}

static bool refresh_shell(void)
{
    select_bottom();
    print_at(0, 1, "\x1b[36mREFRESHING THREADS...\x1b[39m");
    return t3_client_load_shell(&t3_client, &shell_snapshot) == 0;
}

static void add_render_line(const char *prefix, const char *text)
{
    char line[SCREEN_COLUMNS + 1];
    snprintf(line, sizeof(line), "%-5.5s%-26.26s", prefix, text);
    if (render_line_count == MAX_RENDER_LINES) {
        memmove(render_lines, render_lines + 1,
                sizeof(render_lines[0]) * (MAX_RENDER_LINES - 1));
        render_line_count--;
    }
    snprintf(render_lines[render_line_count++], sizeof(render_lines[0]), "%s", line);
}

static void add_message_lines(const T3Message *message)
{
    char normalized[T3_MESSAGE_TEXT_SIZE];
    char prefix[6];
    size_t out = 0;
    const unsigned char *input = (const unsigned char *)message->text;
    bool first_line = true;
    snprintf(prefix, sizeof(prefix), "%s", !strcmp(message->role, "user") ? "YOU> " :
                                      !strcmp(message->role, "assistant") ? "T3>  " : "SYS> ");
    while (*input && out + 1 < sizeof(normalized)) {
        unsigned char c = *input++;
        if (c == '\r')
            continue;
        if (c == '\t')
            c = ' ';
        if (c >= 128) {
            while ((*input & 0xc0) == 0x80)
                input++;
            c = '?';
        }
        if (c < 32 && c != '\n')
            c = ' ';
        normalized[out++] = (char)c;
    }
    normalized[out] = '\0';

    char *cursor = normalized;
    if (!cursor[0]) {
        add_render_line(prefix, message->streaming ? "..." : "(empty)");
        return;
    }
    while (*cursor) {
        char segment[28];
        size_t length = strcspn(cursor, "\n");
        if (length == 0) {
            add_render_line(first_line ? prefix : "     ", "");
            first_line = false;
            cursor++;
            continue;
        }
        while (length) {
            size_t take = length > 26 ? 26 : length;
            if (take < length) {
                size_t split = take;
                while (split > 0 && cursor[split] != ' ')
                    split--;
                if (split > 8)
                    take = split;
            }
            memcpy(segment, cursor, take);
            segment[take] = '\0';
            add_render_line(first_line ? prefix : "     ", segment);
            first_line = false;
            cursor += take;
            length -= take;
            while (*cursor == ' ') {
                cursor++;
                if (length)
                    length--;
            }
        }
        if (*cursor == '\n')
            cursor++;
    }
}

static void build_render_lines(void)
{
    render_line_count = 0;
    for (int i = 0; i < thread_snapshot.message_count; i++) {
        if (i)
            add_render_line("", "");
        add_message_lines(&thread_snapshot.messages[i]);
    }
    if (!render_line_count)
        add_render_line("", "No messages yet.");
}

static void render_thread(int offset_from_bottom)
{
    char title[SCREEN_COLUMNS + 1];
    char status[32];
    int last = render_line_count - offset_from_bottom;
    int first = last - HISTORY_ROWS;
    if (first < 0)
        first = 0;
    truncate_for_row(title, sizeof(title), thread_snapshot.title, 30);
    select_top();
    clear_selected();
    print_at(0, 1, "\x1b[36m");
    print_at(0, 1, title);
    print_at(0, 31, "\x1b[39m");
    snprintf(status, sizeof(status), "%-15.15s%s", thread_snapshot.status,
             offset_from_bottom ? "  [SCROLLED]" : "");
    print_at(1, 1, status);
    print_at(2, 1, "------------------------------");
    for (int row = 0; row < HISTORY_ROWS; row++) {
        int index = first + row;
        if (index < last && index < render_line_count) {
            iprintf("\x1b[%d;0H", row + 3);
            if (!strncmp(render_lines[index], "YOU> ", 5))
                iprintf("\x1b[36mYOU  \x1b[39m%.26s", render_lines[index] + 5);
            else if (!strncmp(render_lines[index], "T3>  ", 5))
                iprintf("\x1b[32mT3   \x1b[39m%.26s", render_lines[index] + 5);
            else if (!strncmp(render_lines[index], "SYS> ", 5))
                iprintf("\x1b[33mSYS  \x1b[39m%.26s", render_lines[index] + 5);
            else
                iprintf("%.31s", render_lines[index]);
        }
    }
    print_at(20, 1, "------------------------------");
    print_at(21, 1, "\x1b[36mA\x1b[39m Reply  \x1b[36mX\x1b[39m Refresh  \x1b[36mB\x1b[39m Back");
    print_at(22, 1, "\x1b[36mUP/DN\x1b[39m Line   \x1b[36mL/R\x1b[39m Page");
    print_at(23, 1, "\x1b[36mSTART\x1b[39m Exit");

    select_bottom();
    clear_selected();
    print_at(0, 1, "\x1b[36mTHREAD INFO\x1b[39m");
    print_at(1, 1, "------------------------------");
    print_at(3, 1, "\x1b[36mRUNTIME\x1b[39m");
    print_at(4, 3, thread_snapshot.runtime_mode);
    print_at(6, 1, "\x1b[36mINTERACTION\x1b[39m");
    print_at(7, 3, thread_snapshot.interaction_mode);
    print_at(10, 1, "\x1b[36mCONTROLS\x1b[39m");
    print_at(12, 3, "A       Write a reply");
    print_at(13, 3, "X       Refresh now");
    print_at(14, 3, "UP/DN   Scroll a line");
    print_at(15, 3, "L/R     Scroll a page");
    print_at(16, 3, "B       Thread list");
    print_at(17, 3, "START   Exit");
    print_at(21, 1, "Replies keep this thread's");
    print_at(22, 1, "current runtime and mode.");
}

static void make_uuid(char output[37])
{
    unsigned char bytes[16];
    for (int i = 0; i < 16; i++) {
        random_state ^= random_state << 13;
        random_state ^= random_state >> 17;
        random_state ^= random_state << 5;
        bytes[i] = (unsigned char)(random_state & 0xff);
    }
    bytes[6] = (unsigned char)((bytes[6] & 0x0f) | 0x40);
    bytes[8] = (unsigned char)((bytes[8] & 0x3f) | 0x80);
    snprintf(output, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
             "%02x%02x%02x%02x%02x%02x",
             bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6],
             bytes[7], bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13],
             bytes[14], bytes[15]);
}

static void make_timestamp(char output[T3_TIMESTAMP_SIZE])
{
    time_t now = time(NULL);
    struct tm *utc = gmtime(&now);
    if (!utc || now < 946684800) {
        snprintf(output, T3_TIMESTAMP_SIZE, "%s", "2026-01-01T00:00:00.000Z");
        return;
    }
    strftime(output, T3_TIMESTAMP_SIZE, "%Y-%m-%dT%H:%M:%S.000Z", utc);
}

static bool compose_and_send(void)
{
    char text[MAX_COMPOSE + 1] = {0};
    char command_id[37];
    char message_id[37];
    char created_at[T3_TIMESTAMP_SIZE];
    if (!keyboard_entry("Reply to T3 Code", "Touch the keyboard below. ENTER sends; B cancels.",
                        text, sizeof(text), false))
        return false;
    size_t start = 0;
    size_t length = strlen(text);
    while (start < length && isspace((unsigned char)text[start]))
        start++;
    while (length > start && isspace((unsigned char)text[length - 1]))
        text[--length] = '\0';
    if (start)
        memmove(text, text + start, length - start + 1);
    if (!text[0])
        return false;
    make_uuid(command_id);
    make_uuid(message_id);
    make_timestamp(created_at);
    select_bottom();
    clear_selected();
    print_at(10, 8, "Sending reply...");
    if (t3_client_send_reply(&t3_client, &thread_snapshot, text, command_id, message_id,
                             created_at) < 0) {
        show_error("Reply failed", t3_client.error);
        select_bottom();
        clear_selected();
        print_at(21, 1, "\x1b[36mA\x1b[39m Thread view   \x1b[36mB\x1b[39m Threads");
        wait_for_choice();
        return false;
    }
    return true;
}

static AppAction thread_detail_loop(const char *thread_id)
{
    int offset = 0;
    int poll_frames = 0;
    bool refresh = true;
    while (pmMainLoop()) {
        if (refresh) {
            select_bottom();
            clear_selected();
            print_at(10, 8, "Loading thread...");
            if (t3_client_load_thread(&t3_client, thread_id, &thread_snapshot) < 0) {
                show_error("Thread failed", t3_client.error);
                select_bottom();
                clear_selected();
                print_at(20, 1, "\x1b[36mX\x1b[39m Retry   \x1b[36mB\x1b[39m Threads");
                print_at(22, 1, "\x1b[36mSTART\x1b[39m Exit");
                int choice = wait_for_choice();
                if (choice & KEY_START)
                    return APP_EXIT;
                if (choice & KEY_B)
                    return APP_CONTINUE;
                refresh = true;
                continue;
            }
            build_render_lines();
            if (offset > render_line_count - 1)
                offset = render_line_count - 1;
            if (offset < 0)
                offset = 0;
            render_thread(offset);
            refresh = false;
            poll_frames = 0;
        }
        swiWaitForVBlank();
        scanKeys();
        int down = keysDownRepeat();
        if (down & KEY_START)
            return APP_EXIT;
        if (down & KEY_B)
            return APP_CONTINUE;
        if (down & KEY_X)
            refresh = true;
        if (down & KEY_A) {
            bool sent = compose_and_send();
            offset = 0;
            refresh = sent;
            if (!sent)
                render_thread(offset);
        }
        if (down & KEY_UP) {
            if (offset < render_line_count - 1)
                offset++;
            render_thread(offset);
        }
        if (down & KEY_DOWN) {
            if (offset > 0)
                offset--;
            render_thread(offset);
        }
        if (down & KEY_L) {
            offset += HISTORY_ROWS;
            if (offset > render_line_count - 1)
                offset = render_line_count - 1;
            render_thread(offset);
        }
        if (down & KEY_R) {
            offset -= HISTORY_ROWS;
            if (offset < 0)
                offset = 0;
            render_thread(offset);
        }
        poll_frames++;
        bool busy = !strcmp(thread_snapshot.status, "running") ||
                    !strcmp(thread_snapshot.status, "starting");
        if (offset == 0 && poll_frames >= (busy ? 180 : 900))
            refresh = true;
    }
    return APP_EXIT;
}

static AppAction thread_list_loop(void)
{
    int selected = 0;
    bool refresh = true;
    render_brand();
    while (pmMainLoop()) {
        if (refresh) {
            if (!refresh_shell()) {
                show_error("Could not load threads", t3_client.error);
                select_bottom();
                clear_selected();
                print_at(20, 1, "\x1b[36mA\x1b[39m Retry");
                print_at(21, 1, "\x1b[36mSELECT\x1b[39m Setup");
                print_at(22, 1, "\x1b[36mSTART\x1b[39m Exit");
                int choice = wait_for_choice();
                if (choice & KEY_START)
                    return APP_EXIT;
                if (choice & KEY_SELECT)
                    return APP_RECONFIGURE;
                refresh = true;
                continue;
            }
            if (selected >= shell_snapshot.count)
                selected = shell_snapshot.count ? shell_snapshot.count - 1 : 0;
            render_thread_list(selected);
            refresh = false;
        }
        swiWaitForVBlank();
        scanKeys();
        int down = keysDownRepeat();
        if (down & KEY_START)
            return APP_EXIT;
        if (down & KEY_X)
            refresh = true;
        if ((down & KEY_UP) && selected > 0) {
            selected--;
            render_thread_list(selected);
        }
        if ((down & KEY_DOWN) && selected + 1 < shell_snapshot.count) {
            selected++;
            render_thread_list(selected);
        }
        if ((down & KEY_A) && shell_snapshot.count) {
            AppAction action = thread_detail_loop(shell_snapshot.threads[selected].id);
            if (action == APP_EXIT)
                return action;
            render_brand();
            refresh = true;
        }
        if (down & KEY_SELECT) {
            select_top();
            clear_selected();
            print_at(0, 1, "\x1b[33mREPLACE SAVED PAIRING?\x1b[39m");
            print_at(1, 1, "------------------------------");
            print_at(5, 1, "This removes the bearer token");
            print_at(6, 1, "from this SD card only.");
            print_at(20, 1, "\x1b[36mA\x1b[39m Replace   \x1b[36mB\x1b[39m Cancel");
            int choice = wait_for_choice();
            if (choice & KEY_A)
                return APP_RECONFIGURE;
            render_brand();
            render_thread_list(selected);
        }
    }
    return APP_EXIT;
}

static void initialize_screens(void)
{
    videoSetMode(MODE_0_2D);
    videoSetModeSub(MODE_0_2D);
    vramSetBankA(VRAM_A_MAIN_BG);
    vramSetBankC(VRAM_C_SUB_BG);
    consoleInit(&top_screen, 2, BgType_Text4bpp, BgSize_T_256x256, 31, 0, true, true);
    consoleInit(&bottom_screen, 2, BgType_Text4bpp, BgSize_T_256x256, 31, 0, false, true);
    keyboardInit(NULL, 3, BgType_Text4bpp, BgSize_T_256x512, 20, 4, false, true);
    keysSetRepeat(25, 5);
}

#ifdef T3DS_UI_PREVIEW
static void load_preview_shell(void)
{
    static const char *titles[] = {
        "Clean up the DS interface",
        "Fix authentication flow",
        "Mobile navigation polish",
        "Release checklist",
        "Investigate Wi-Fi timeout",
        "Write API documentation",
        "Refactor snapshot parser",
        "Add reply confirmation"
    };
    memset(&shell_snapshot, 0, sizeof(shell_snapshot));
    for (int i = 0; i < (int)(sizeof(titles) / sizeof(titles[0])); i++) {
        T3ThreadShell *thread = &shell_snapshot.threads[shell_snapshot.count++];
        snprintf(thread->id, sizeof(thread->id), "preview-thread-%d", i);
        snprintf(thread->title, sizeof(thread->title), "%s", titles[i]);
        snprintf(thread->status, sizeof(thread->status), "%s",
                 i == 0 ? "running" : "idle");
        thread->pending = i == 1;
    }
}

static void load_preview_thread(void)
{
    memset(&thread_snapshot, 0, sizeof(thread_snapshot));
    snprintf(thread_snapshot.title, sizeof(thread_snapshot.title), "%s",
             "Clean up the DS interface");
    snprintf(thread_snapshot.status, sizeof(thread_snapshot.status), "%s", "running");
    snprintf(thread_snapshot.runtime_mode, sizeof(thread_snapshot.runtime_mode), "%s",
             "full-access");
    snprintf(thread_snapshot.interaction_mode, sizeof(thread_snapshot.interaction_mode), "%s",
             "default");

    thread_snapshot.message_count = 3;
    snprintf(thread_snapshot.messages[0].role, sizeof(thread_snapshot.messages[0].role),
             "%s", "user");
    snprintf(thread_snapshot.messages[0].text, sizeof(thread_snapshot.messages[0].text),
             "%s", "The thread view needs to stay readable on both screens.");
    snprintf(thread_snapshot.messages[1].role, sizeof(thread_snapshot.messages[1].role),
             "%s", "assistant");
    snprintf(thread_snapshot.messages[1].text, sizeof(thread_snapshot.messages[1].text),
             "%s", "I fixed the keyboard VRAM collision and moved every element onto "
                   "explicit rows so long lines cannot push the footer off-screen.");
    snprintf(thread_snapshot.messages[2].role, sizeof(thread_snapshot.messages[2].role),
             "%s", "user");
    snprintf(thread_snapshot.messages[2].text, sizeof(thread_snapshot.messages[2].text),
             "%s", "Show me the result in the emulator.");
    build_render_lines();
}

static int run_ui_preview(void)
{
    bool detail = false;
    snprintf(app_config.server, sizeof(app_config.server), "%s",
             "http://192.168.0.210:3773");
    load_preview_shell();
    load_preview_thread();
    render_brand();
    render_thread_list(0);
    while (pmMainLoop()) {
        swiWaitForVBlank();
        scanKeys();
        int down = keysDownRepeat();
        if (down & KEY_START)
            break;
        if ((down & KEY_A) && !detail) {
            detail = true;
            render_thread(0);
        } else if ((down & KEY_B) && detail) {
            detail = false;
            render_brand();
            render_thread_list(0);
        } else if (down & KEY_X) {
            char preview[96] = "Reply from the Nintendo DS";
            keyboard_entry("WRITE A REPLY", "Compose below. ENTER sends; B cancels.",
                           preview, sizeof(preview), false);
            if (detail)
                render_thread(0);
            else {
                render_brand();
                render_thread_list(0);
            }
        }
    }
    return 0;
}
#endif

int main(void)
{
    bool has_storage;
    bool has_config;
    AppAction action;
    initialize_screens();
    random_state = (uint32_t)time(NULL) ^ (uint32_t)REG_VCOUNT ^ 0x74336473u;
#ifdef T3DS_UI_PREVIEW
    return run_ui_preview();
#endif
    has_storage = config_storage_init();
    has_config = config_load(&app_config);
    if (!has_config && !collect_configuration(&app_config))
        return 0;
    if (!connect_wifi())
        return 0;

    for (;;) {
        if (!initialize_client(&app_config)) {
            select_bottom();
            clear_selected();
            print_at(20, 1, "\x1b[36mA\x1b[39m Retry");
            print_at(21, 1, "\x1b[36mSELECT\x1b[39m New setup");
            print_at(22, 1, "\x1b[36mSTART\x1b[39m Exit");
            int choice = wait_for_choice();
            if (choice & KEY_START)
                break;
            if (choice & KEY_SELECT) {
                memset(&app_config, 0, sizeof(app_config));
                if (!collect_configuration(&app_config))
                    break;
            }
            continue;
        }
        if (has_storage)
            config_save(&app_config);
        action = thread_list_loop();
        if (action == APP_EXIT)
            break;
        if (action == APP_RECONFIGURE) {
            config_remove();
            memset(&app_config, 0, sizeof(app_config));
            if (!collect_configuration(&app_config))
                break;
        }
    }
    Wifi_DisconnectAP();
    clear_both();
    select_top();
    print_at(10, 4, "T3 Code DS disconnected.");
    return 0;
}
