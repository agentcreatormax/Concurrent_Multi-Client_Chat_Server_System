// fork_server.c
// Fork-based chat server with AUTH-expected LOGIN, BROADCAST, PRIVATE, ACTIVE_USERS,
// SET_STATUS, STATUS, DISCONNECT and HISTORY functionality.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <errno.h>

#define BUFFER_SIZE 2048
#define MAX_CLIENTS 100
#define MAX_HISTORY 5000

static int PORT = 8080; // default; may be overridden from argv

typedef struct {
    char username[100];
    char ip[INET_ADDRSTRLEN];
    int port;
    int socket;
    int pipe_fd; // parent read end
    char status[20];
} ClientInfo;

typedef struct {
    time_t ts;
    char type[16];   // "BROADCAST" or "PRIVATE"
    char from[100];
    char to[100];    // target username or "ALL"
    char msg[1024];
} HistoryEntry;

ClientInfo clients[MAX_CLIENTS];
int client_count = 0;

HistoryEntry history_store[MAX_HISTORY];
int history_count = 0;

void handle_sigchld(int sig){
    (void)sig;
    while(waitpid(-1, NULL, WNOHANG) > 0) ;
}

int find_user_index(const char *username){
    for(int i = 0; i < client_count; ++i){
        if (clients[i].username[0] != '\0' && strcmp(clients[i].username, username) == 0)
            return i;
    }
    return -1;
}

void add_history_entry(const char *type, const char *from, const char *to, const char *msg){
    if (history_count >= MAX_HISTORY) {
        // simple rollover: overwrite oldest (shift left by 1)
        memmove(&history_store[0], &history_store[1], sizeof(HistoryEntry) * (MAX_HISTORY - 1));
        history_count = MAX_HISTORY - 1;
    }
    HistoryEntry *h = &history_store[history_count++];
    h->ts = time(NULL);
    snprintf(h->type, sizeof(h->type), "%s", type ? type : "");
    snprintf(h->from, sizeof(h->from), "%s", from ? from : "");
    snprintf(h->to, sizeof(h->to), "%s", to ? to : "");
    snprintf(h->msg, sizeof(h->msg), "%s", msg ? msg : "");
}

// Child handles a single client socket, translates client text commands to structured messages
// and writes them to the parent over write_pipe (no trailing newline required).
void child_process(int client_sock, int write_pipe) {
    char buffer[BUFFER_SIZE];
    int bytes;
    char username[100];

    // Expect initial "LOGIN <username>\n"
    bytes = recv(client_sock, buffer, BUFFER_SIZE - 1, 0);
    if (bytes <= 0) { close(client_sock); close(write_pipe); exit(0); }
    buffer[bytes] = '\0';
    // strip trailing newline
    if (buffer[strlen(buffer)-1] == '\n') buffer[strlen(buffer)-1] = '\0';

    if (strncmp(buffer, "LOGIN ", 6) != 0) {
        close(client_sock);
        close(write_pipe);
        exit(0);
    }
    snprintf(username, sizeof(username), "%.99s", buffer + 6);

    // notify parent that a new user logged in on this socket
    char msg[BUFFER_SIZE];
    snprintf(msg, sizeof(msg), "NEWUSER %s", username);
    write(write_pipe, msg, strlen(msg));

    // Main loop: receive client commands and convert them to structured messages to parent
    while (1) {
        bytes = recv(client_sock, buffer, BUFFER_SIZE - 1, 0);
        if (bytes <= 0) {
            // connection closed unexpectedly
            snprintf(msg, sizeof(msg), "DISCONNECT %s", username);
            write(write_pipe, msg, strlen(msg));
            break;
        }
        buffer[bytes] = '\0';
        // strip trailing newline(s)
        while (strlen(buffer) > 0 && (buffer[strlen(buffer)-1] == '\n' || buffer[strlen(buffer)-1] == '\r'))
            buffer[strlen(buffer)-1] = '\0';

        if (strncmp(buffer, "DISCONNECT", 10) == 0 || strncmp(buffer, "Bye", 3) == 0) {
            snprintf(msg, sizeof(msg), "DISCONNECT %s", username);
            write(write_pipe, msg, strlen(msg));
            break;
        }
        else if (strncmp(buffer, "PRIVATE ", 8) == 0) {
            // PRIVATE <target> <message...>
            snprintf(msg, sizeof(msg), "PRIVATE %s %s", username, buffer + 8);
            write(write_pipe, msg, strlen(msg));
        }
        else if (strncmp(buffer, "BROADCAST ", 10) == 0) {
            snprintf(msg, sizeof(msg), "BROADCAST %s %s", username, buffer + 10);
            write(write_pipe, msg, strlen(msg));
        }
        else if (strncmp(buffer, "ACTIVE_USERS", 12) == 0) {
            snprintf(msg, sizeof(msg), "ACTIVE_USERS %s", username);
            write(write_pipe, msg, strlen(msg));
        }
        else if (strncmp(buffer, "SET_STATUS ", 11) == 0) {
            // SET_STATUS <status>
            snprintf(msg, sizeof(msg), "SET_STATUS %s %s", username, buffer + 11);
            write(write_pipe, msg, strlen(msg));
        }
        else if (strncmp(buffer, "STATUS ", 7) == 0) {
            // STATUS <target>
            snprintf(msg, sizeof(msg), "STATUS_REQUEST %s %s", username, buffer + 7);
            write(write_pipe, msg, strlen(msg));
        }
        else if (strncmp(buffer, "HISTORY", 7) == 0) {
            // HISTORY (ask for history involving this user)
            snprintf(msg, sizeof(msg), "HISTORY_REQUEST %s", username);
            write(write_pipe, msg, strlen(msg));
        }
        else {
            // default: treat as broadcast
            snprintf(msg, sizeof(msg), "BROADCAST %s %s", username, buffer);
            write(write_pipe, msg, strlen(msg));
        }
    }

    close(client_sock);
    close(write_pipe);
    exit(0);
}

void send_history_to_user(int requester_idx) {
    if (requester_idx < 0 || requester_idx >= client_count) return;
    int sock = clients[requester_idx].socket;
    char out[BUFFER_SIZE];
    struct tm tmbuf;
    for (int i = 0; i < history_count; ++i) {
        HistoryEntry *h = &history_store[i];
        // filter: include if requester is involved (from or to) or broadcast to ALL
        if (strcmp(h->to, "ALL") == 0 ||
            strcmp(h->from, clients[requester_idx].username) == 0 ||
            strcmp(h->to, clients[requester_idx].username) == 0) {

            localtime_r(&h->ts, &tmbuf);
            char timestr[64];
            strftime(timestr, sizeof(timestr), "%Y-%m-%d %H:%M:%S", &tmbuf);

            // Format: [timestamp] TYPE from: <from> to: <to> : <msg>\n
            snprintf(out, sizeof(out), "[%s] %s from:%s to:%s : %s\n",
                     timestr, h->type, h->from, h->to, h->msg);
            send(sock, out, strlen(out), 0);
        }
    }
    // terminator
    snprintf(out, sizeof(out), "END_OF_HISTORY\n");
    send(sock, out, strlen(out), 0);
}

int main(int argc, char *argv[]) {
    int server_sock;
    struct sockaddr_in server_addr, client_addr;
    socklen_t addrlen;
    fd_set readfds;
    char buffer[BUFFER_SIZE];

    if (argc >= 3) {
        // argv[1] is DS port (unused here), argv[2] is server port
        PORT = atoi(argv[2]);
        if (PORT <= 0) PORT = 8080;
    }

    signal(SIGCHLD, handle_sigchld);

    server_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (server_sock < 0) { perror("socket"); exit(EXIT_FAILURE); }

    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(PORT);

    if (bind(server_sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("bind"); exit(EXIT_FAILURE);
    }
    if (listen(server_sock, 10) < 0) {
        perror("listen"); exit(EXIT_FAILURE);
    }

    printf("Chat Server (fork) running on port %d\n", PORT);

    while (1) {
        FD_ZERO(&readfds);
        FD_SET(server_sock, &readfds);
        int maxfd = server_sock;

        for (int i = 0; i < client_count; ++i) {
            if (clients[i].pipe_fd > 0) {
                FD_SET(clients[i].pipe_fd, &readfds);
                if (clients[i].pipe_fd > maxfd) maxfd = clients[i].pipe_fd;
            }
        }

        int activity = select(maxfd + 1, &readfds, NULL, NULL, NULL);
        if (activity < 0) {
            if (errno == EINTR) continue;
            perror("select");
            continue;
        }

        // New connection
        if (FD_ISSET(server_sock, &readfds)) {
            addrlen = sizeof(client_addr);
            int client_sock = accept(server_sock, (struct sockaddr *)&client_addr, &addrlen);
            if (client_sock < 0) { perror("accept"); continue; }

            // create pipe for child->parent signaling
            int pipefd[2];
            if (pipe(pipefd) < 0) { perror("pipe"); close(client_sock); continue; }

            // initialize slot (username filled later in NEWUSER)
            if (client_count >= MAX_CLIENTS) {
                const char *msg = "Server full\n";
                send(client_sock, msg, strlen(msg), 0);
                close(client_sock);
                close(pipefd[0]); close(pipefd[1]);
                continue;
            }

            clients[client_count].socket = client_sock;
            clients[client_count].pipe_fd = pipefd[0];
            clients[client_count].username[0] = '\0';
            clients[client_count].ip[0] = '\0';
            clients[client_count].port = 0;
            strcpy(clients[client_count].status, "away"); // default

            pid_t pid = fork();
            if (pid < 0) {
                perror("fork");
                close(client_sock);
                close(pipefd[0]); close(pipefd[1]);
                continue;
            } else if (pid == 0) {
                // child: will handle client and write to pipefd[1]
                close(server_sock);
                close(pipefd[0]); // child writes
                child_process(client_sock, pipefd[1]);
                // child_process exits
            } else {
                // parent
                close(pipefd[1]); // parent reads
                printf("Accepted connection (child pid %d), awaiting LOGIN from client.\n", pid);
                client_count++;
            }
        }

        // handle messages from child pipes
        for (int i = 0; i < client_count; ++i) {
            int pfd = clients[i].pipe_fd;
            if (pfd <= 0) continue;
            if (!FD_ISSET(pfd, &readfds)) continue;

            int bytes = read(pfd, buffer, BUFFER_SIZE - 1);
            if (bytes <= 0) {
                // child died / pipe closed: remove this client
                close(clients[i].socket);
                close(clients[i].pipe_fd);
                for (int k = i; k < client_count - 1; ++k) clients[k] = clients[k+1];
                client_count--;
                // break so outer loop rebuilds FD set safely
                break;
            }
            buffer[bytes] = '\0';

            // NEWUSER <username>
            if (strncmp(buffer, "NEWUSER ", 8) == 0) {
                char username[100];
                sscanf(buffer, "NEWUSER %99s", username);
                strncpy(clients[i].username, username, sizeof(clients[i].username)-1);

                // get peer ip/port
                struct sockaddr_in peer;
                socklen_t plen = sizeof(peer);
                if (getpeername(clients[i].socket, (struct sockaddr *)&peer, &plen) == 0) {
                    inet_ntop(AF_INET, &peer.sin_addr, clients[i].ip, sizeof(clients[i].ip));
                    clients[i].port = ntohs(peer.sin_port);
                } else {
                    strcpy(clients[i].ip, "0.0.0.0");
                    clients[i].port = 0;
                }
                printf("User Connected: %s (%s:%d)\n", clients[i].username, clients[i].ip, clients[i].port);
            }
            // DISCONNECT <username>
            else if (strncmp(buffer, "DISCONNECT ", 11) == 0) {
                char user[100];
                sscanf(buffer, "DISCONNECT %99s", user);
                int idx = find_user_index(user);
                if (idx != -1) {
                    printf("User %s disconnected\n", user);
                    close(clients[idx].socket);
                    close(clients[idx].pipe_fd);
                    for (int k = idx; k < client_count - 1; ++k) clients[k] = clients[k+1];
                    client_count--;
                }
                // rebuild FD set
                break;
            }
            // PRIVATE <sender> <target> <message...>
            else if (strncmp(buffer, "PRIVATE ", 8) == 0) {
                char sender[100], target[100], message[BUFFER_SIZE];
                if (sscanf(buffer, "PRIVATE %99s %99s %[^\n]", sender, target, message) >= 2) {
                    int idx = find_user_index(target);
                    if (idx == -1) {
                        int sidx = find_user_index(sender);
                        if (sidx != -1) {
                            char err[] = "Error: User not found or not active\n";
                            send(clients[sidx].socket, err, strlen(err), 0);
                        }
                    } else {
                        char out[BUFFER_SIZE];
                        snprintf(out, sizeof(out), "From %s: %s\n", sender, message);
                        send(clients[idx].socket, out, strlen(out), 0);
                        // add history entry
                        add_history_entry("PRIVATE", sender, target, message);
                    }
                }
            }
            // BROADCAST <sender> <message...>
            else if (strncmp(buffer, "BROADCAST ", 10) == 0) {
                char sender[100], message[BUFFER_SIZE];
                if (sscanf(buffer, "BROADCAST %99s %[^\n]", sender, message) >= 1) {
                    char out[BUFFER_SIZE];
                    snprintf(out, sizeof(out), "Broadcast from %s: %s\n", sender, message);
                    for (int j = 0; j < client_count; ++j) {
                        if (clients[j].username[0] != '\0' && strcmp(clients[j].username, sender) != 0) {
                            send(clients[j].socket, out, strlen(out), 0);
                        }
                    }
                    // add history entry with to = "ALL"
                    add_history_entry("BROADCAST", sender, "ALL", message);
                }
            }
            // ACTIVE_USERS <requester>
            else if (strncmp(buffer, "ACTIVE_USERS ", 13) == 0) {
                char requester[100];
                sscanf(buffer, "ACTIVE_USERS %99s", requester);
                int idx = find_user_index(requester);
                if (idx != -1) {
                    char out[BUFFER_SIZE];
                    snprintf(out, sizeof(out), "Active Users: %d\n", client_count);
                    send(clients[idx].socket, out, strlen(out), 0);
                    for (int j = 0, n = 1; j < client_count; ++j) {
                        if (clients[j].username[0] != '\0') {
                            snprintf(out, sizeof(out), "%d. %s\n", n++, clients[j].username);
                            send(clients[idx].socket, out, strlen(out), 0);
                        }
                    }
                }
            }
            // SET_STATUS <user> <status>
            else if (strncmp(buffer, "SET_STATUS ", 11) == 0) {
                char user[100], status[64];
                if (sscanf(buffer, "SET_STATUS %99s %63s", user, status) >= 2) {
                    int idx = find_user_index(user);
                    if (idx != -1) {
                        strncpy(clients[idx].status, status, sizeof(clients[idx].status)-1);
                        clients[idx].status[sizeof(clients[idx].status)-1] = '\0';
                        char out[128];
                        snprintf(out, sizeof(out), "Status updated to %s\n", status);
                        send(clients[idx].socket, out, strlen(out), 0);
                    }
                }
            }
            // STATUS_REQUEST <requester> <target>
            else if (strncmp(buffer, "STATUS_REQUEST ", 15) == 0) {
                char requester[100], target[100];
                if (sscanf(buffer, "STATUS_REQUEST %99s %99s", requester, target) >= 2) {
                    int r = find_user_index(requester);
                    int t = find_user_index(target);
                    if (r != -1) {
                        char out[256];
                        if (t == -1) {
                            snprintf(out, sizeof(out), "User %s not online\n", target);
                        } else {
                            snprintf(out, sizeof(out), "%s status: %s\n", target, clients[t].status);
                        }
                        send(clients[r].socket, out, strlen(out), 0);
                    }
                }
            }
            // HISTORY_REQUEST <requester>
            else if (strncmp(buffer, "HISTORY_REQUEST ", 16) == 0) {
                char requester[100];
                if (sscanf(buffer, "HISTORY_REQUEST %99s", requester) >= 1) {
                    int idx = find_user_index(requester);
                    if (idx != -1) {
                        send_history_to_user(idx);
                    }
                }
            }
            else {
                // Unknown command from child; you can log it
                printf("Parent got unknown child message: %s\n", buffer);
            }
        } // end for pipes
    } // end while

    close(server_sock);
    return 0;
}