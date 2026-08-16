// select_server.c
// Select-based chat server with LOGIN, BROADCAST, PRIVATE, ACTIVE_USERS, SET_STATUS, STATUS, HISTORY
// Compile: gcc select_server.c -o select_server
// Usage: ./select_server

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <time.h>
#include <errno.h>

#define BUFFER_SIZE 2048
#define MAX_HISTORY 2000
#define MAX_CLIENTS_DEFAULT 10

static int PORT = 8080; // default; may be overridden from argv
#define MAX_CLIENTS MAX_CLIENTS_DEFAULT

typedef struct {
    int fd;
    char username[100];
    char ip[INET_ADDRSTRLEN];
    int port;
    char status[32];
    int active;
} ClientSlot;

typedef struct {
    time_t ts;
    char type[16];
    char from[100];
    char to[100];
    char msg[BUFFER_SIZE];
} HistoryEntry;

ClientSlot clients[MAX_CLIENTS];
HistoryEntry history_arr[MAX_HISTORY];
int history_count = 0;

void add_history(const char *type, const char *from, const char *to, const char *msg) {
    HistoryEntry *h = &history_arr[history_count % MAX_HISTORY];
    h->ts = time(NULL);
    snprintf(h->type, sizeof(h->type), "%s", type ? type : "");
    snprintf(h->from, sizeof(h->from), "%s", from ? from : "");
    snprintf(h->to, sizeof(h->to), "%s", to ? to : "");
    snprintf(h->msg, sizeof(h->msg), "%s", msg ? msg : "");
    history_count++;
}

void send_history_to_fd(int fd, const char *requester) {
    char line[BUFFER_SIZE+128];
    int start = 0;
    if (history_count > MAX_HISTORY) start = history_count - MAX_HISTORY;
    for (int i = start; i < history_count; ++i) {
        HistoryEntry *h = &history_arr[i % MAX_HISTORY];
        if (strcmp(h->from, requester) == 0 || strcmp(h->to, requester) == 0 || strcmp(h->to, "ALL") == 0) {
            struct tm tm;
            localtime_r(&h->ts, &tm);
            char timestr[64];
            strftime(timestr, sizeof(timestr), "%Y-%m-%d %H:%M:%S", &tm);
            snprintf(line, sizeof(line), "%s -> %.15s -> from:%.99s to:%.99s -> %.1023s\n",
                     timestr, h->type, h->from, h->to, h->msg);
            send(fd, line, strlen(line), 0);
        }
    }
}

int find_slot_by_name(const char *name) {
    for (int i = 0; i < MAX_CLIENTS; ++i)
        if (clients[i].active && strcmp(clients[i].username, name) == 0) return i;
    return -1;
}

int main(int argc, char *argv[]) {
    int server_socket, new_socket, max_fd;
    fd_set read_fds;
    struct sockaddr_in server_addr, client_addr;
    socklen_t addr_len;
    char buffer[BUFFER_SIZE];

    if (argc >= 3) {
        PORT = atoi(argv[2]);
        if (PORT <= 0) PORT = 8080;
    }

    for (int i = 0; i < MAX_CLIENTS; ++i) {
        clients[i].fd = 0; clients[i].active = 0; clients[i].username[0] = '\0';
        strcpy(clients[i].status, "away");
    }

    server_socket = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1; setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET; server_addr.sin_addr.s_addr = INADDR_ANY; server_addr.sin_port = htons(PORT);

    if (bind(server_socket, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) { perror("bind"); return 1; }
    if (listen(server_socket, 5) < 0) { perror("listen"); return 1; }

    printf("Select-based Chat Server running on port %d\nMax clients = %d\n", PORT, MAX_CLIENTS);

    while (1) {
        FD_ZERO(&read_fds);
        FD_SET(server_socket, &read_fds);
        max_fd = server_socket;

        for (int i = 0; i < MAX_CLIENTS; ++i) {
            if (clients[i].active) {
                FD_SET(clients[i].fd, &read_fds);
                if (clients[i].fd > max_fd) max_fd = clients[i].fd;
            }
        }

        int rv = select(max_fd + 1, &read_fds, NULL, NULL, NULL);
        if (rv < 0) {
            if (errno == EINTR) continue;
            perror("select"); break;
        }

        if (FD_ISSET(server_socket, &read_fds)) {
            addr_len = sizeof(client_addr);
            new_socket = accept(server_socket, (struct sockaddr *)&client_addr, &addr_len);
            if (new_socket < 0) { perror("accept"); continue; }
            int added = 0;
            for (int i = 0; i < MAX_CLIENTS; ++i) {
                if (!clients[i].active) {
                    clients[i].fd = new_socket; clients[i].active = 1;
                    inet_ntop(AF_INET, &client_addr.sin_addr, clients[i].ip, sizeof(clients[i].ip));
                    clients[i].port = ntohs(client_addr.sin_port);
                    strcpy(clients[i].username, "");
                    strcpy(clients[i].status, "away");
                    added = 1;
                    printf("New connection fd=%d added at index %d\n", new_socket, i);
                    break;
                }
            }
            if (!added) { printf("Max clients reached. Rejecting.\n"); close(new_socket); }
        }

        // handle client sockets
        for (int i = 0; i < MAX_CLIENTS; ++i) {
            int sd = clients[i].fd;
            if (clients[i].active && FD_ISSET(sd, &read_fds)) {
                int bytes = recv(sd, buffer, BUFFER_SIZE - 1, 0);
                if (bytes <= 0) {
                    printf("Client %s disconnected\n", clients[i].username);
                    close(sd);
                    clients[i].fd = 0;
                    clients[i].active = 0;
                    clients[i].username[0] = '\0';
                    continue;
                }
                buffer[bytes] = '\0';
                // trim newline
                while (bytes > 0 && (buffer[bytes-1] == '\n' || buffer[bytes-1] == '\r')) buffer[--bytes] = '\0';

                if (strncmp(buffer, "LOGIN ", 6) == 0) {
                    snprintf(clients[i].username, sizeof(clients[i].username), "%.99s", buffer + 6);
                    printf("User logged in: %s (fd=%d)\n", clients[i].username, sd);
                }
                else if (strncmp(buffer, "DISCONNECT", 10) == 0 || strncmp(buffer, "Bye", 3) == 0) {
                    printf("User %s requested disconnect\n", clients[i].username);
                    close(sd); clients[i].fd = 0; clients[i].active = 0; clients[i].username[0] = '\0';
                }
                else if (strncmp(buffer, "PRIVATE ", 8) == 0) {
                    char target[100], msg[BUFFER_SIZE];
                    if (sscanf(buffer, "PRIVATE %99s %[^\n]", target, msg) >= 2) {
                        int idx = find_slot_by_name(target);
                        if (idx == -1) {
                            send(sd, "Error: User not found or not active\n", 36, 0);
                        } else {
                            char out[BUFFER_SIZE];
                            snprintf(out, sizeof(out), "From %s: %s\n", clients[i].username, msg);
                            send(clients[idx].fd, out, strlen(out), 0);
                            add_history("PRIVATE", clients[i].username, target, msg);
                        }
                    }
                }
                else if (strncmp(buffer, "BROADCAST ", 10) == 0) {
                    char msg[BUFFER_SIZE];
                    strncpy(msg, buffer + 10, sizeof(msg)-1);
                    char out[BUFFER_SIZE];
                    snprintf(out, sizeof(out), "Broadcast from %.99s: %.1023s\n", clients[i].username, msg);
                    for (int j = 0; j < MAX_CLIENTS; ++j) {
                        if (clients[j].active && j != i) send(clients[j].fd, out, strlen(out), 0);
                    }
                    add_history("BROADCAST", clients[i].username, "ALL", msg);
                }
                else if (strncmp(buffer, "ACTIVE_USERS", 12) == 0) {
                    int count = 0;
                    for (int j = 0; j < MAX_CLIENTS; ++j) if (clients[j].active) count++;
                    char reply[BUFFER_SIZE];
                    snprintf(reply, sizeof(reply), "Active Users: %d\n", count);
                    send(sd, reply, strlen(reply), 0);
                    for (int j = 0, n = 1; j < MAX_CLIENTS; ++j) {
                        if (clients[j].active) {
                            snprintf(reply, sizeof(reply), "%d. %.99s\n", n++, clients[j].username);
                            send(sd, reply, strlen(reply), 0);
                        }
                    }
                }
                else if (strncmp(buffer, "SET_STATUS ", 11) == 0) {
                    char status[32];
                    sscanf(buffer + 11, "%31s", status);
                    snprintf(clients[i].status, sizeof(clients[i].status), "%s", status);
                    char out[64];
                    snprintf(out, sizeof(out), "Status updated to %.31s\n", clients[i].status);
                    send(sd, out, strlen(out), 0);
                }
                else if (strncmp(buffer, "STATUS ", 7) == 0) {
                    char target[100];
                    sscanf(buffer + 7, "%99s", target);
                    int idx = find_slot_by_name(target);
                    char out[128];
                    if (idx == -1) snprintf(out, sizeof(out), "User not online\n");
                    else snprintf(out, sizeof(out), "%s status: %.31s\n", target, clients[idx].status);
                    send(sd, out, strlen(out), 0);
                }
                else if (strncmp(buffer, "HISTORY", 7) == 0) {
                    send_history_to_fd(sd, clients[i].username);
                }
                else {
                    // default treat as broadcast
                    char out[BUFFER_SIZE];
                    snprintf(out, sizeof(out), "Broadcast from %.99s: %.1023s\n", clients[i].username, buffer);
                    for (int j = 0; j < MAX_CLIENTS; ++j) if (clients[j].active && j != i) send(clients[j].fd, out, strlen(out), 0);
                    add_history("BROADCAST", clients[i].username, "ALL", buffer);
                }
            }
        }
    }

    close(server_socket);
    return 0;
}