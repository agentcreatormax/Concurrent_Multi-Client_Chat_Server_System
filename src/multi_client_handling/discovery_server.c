// discovery_server.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#define PORT 9090
#define BUFFER_SIZE 1024
#define MAX_USERS 100
#define USER_DB_FILE "users_db.txt"
#define CHAT_SERVER_IP "127.0.0.1"
#define CHAT_SERVER_PORT 8080

typedef struct {
    char username[100];
    char password[100];
    char ip[INET_ADDRSTRLEN];
    int port;
} User;

User users[MAX_USERS];
int user_count = 0;

void load_users() {
    FILE *fp = fopen(USER_DB_FILE, "r");
    if (!fp) return;
    while (fscanf(fp, "%99s %99s %15s %d",
                  users[user_count].username,
                  users[user_count].password,
                  users[user_count].ip,
                  &users[user_count].port) == 4)
    {
        user_count++;
        if (user_count >= MAX_USERS) break;
    }
    fclose(fp);
}

void save_user_to_file(User *u) {
    FILE *fp = fopen(USER_DB_FILE, "a");
    if (!fp) return;
    fprintf(fp, "%s %s %s %d\n", u->username, u->password, u->ip, u->port);
    fclose(fp);
}

int find_user_index(const char *username) {
    for (int i = 0; i < user_count; ++i) {
        if (strcmp(users[i].username, username) == 0) return i;
    }
    return -1;
}

int main() {
    int server_sock, client_sock;
    struct sockaddr_in server_addr, client_addr;
    socklen_t addrlen;

    load_users();

    server_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (server_sock < 0) { perror("socket"); exit(EXIT_FAILURE); }

    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(PORT);

    if (bind(server_sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("bind");
        exit(EXIT_FAILURE);
    }

    if (listen(server_sock, 10) < 0) {
        perror("listen");
        exit(EXIT_FAILURE);
    }

    printf("Discovery Server running on port %d\n", PORT);
    while (1) {
        addrlen = sizeof(client_addr);
        client_sock = accept(server_sock, (struct sockaddr *)&client_addr, &addrlen);
        if (client_sock < 0) { perror("accept"); continue; }

        char buffer[BUFFER_SIZE];
        int bytes = recv(client_sock, buffer, BUFFER_SIZE - 1, 0);
        if (bytes <= 0) { close(client_sock); continue; }
        buffer[bytes] = '\0';

        // Parse: COMMAND username password
        char cmd[64], username[100], password[100];
        cmd[0] = username[0] = password[0] = '\0';
        sscanf(buffer, "%63s %99s %99s", cmd, username, password);

        // Retrieve client IP and port (peer info on discovery connection)
        char peer_ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &client_addr.sin_addr, peer_ip, sizeof(peer_ip));
        int peer_port = ntohs(client_addr.sin_port);

        if (strcasecmp(cmd, "REGISTER") == 0) {
            if (find_user_index(username) != -1) {
                send(client_sock, "REGISTER_FAIL\n", strlen("REGISTER_FAIL\n"), 0);
            } else {
                // create user record and save
                User u;
                strncpy(u.username, username, sizeof(u.username)-1);
                strncpy(u.password, password, sizeof(u.password)-1);
                strncpy(u.ip, peer_ip, sizeof(u.ip)-1);
                u.port = peer_port;

                users[user_count++] = u;
                save_user_to_file(&u);

                send(client_sock, "REGISTER_SUCCESS\n", strlen("REGISTER_SUCCESS\n"), 0);
                printf("Registered user: %s (%s:%d)\n", u.username, u.ip, u.port);
            }
        }
        else if (strcasecmp(cmd, "LOGIN") == 0) {
            int idx = find_user_index(username);
            if (idx == -1) {
                send(client_sock, "USER_NOT_FOUND\n", strlen("USER_NOT_FOUND\n"), 0);
            } else {
                if (strcmp(users[idx].password, password) != 0) {
                    send(client_sock, "LOGIN_FAIL\n", strlen("LOGIN_FAIL\n"), 0);
                } else {
                    // update stored ip/port to current peer (so discovery has mapping)
                    strncpy(users[idx].ip, peer_ip, sizeof(users[idx].ip)-1);
                    users[idx].port = peer_port;

                    // We persist ip/port update (append approach won't update previous entry)
                    // For simplicity, append a new entry to file to record latest mapping.
                    // (If you'd like, implement full rewrite of users_db for persistence)
                    save_user_to_file(&users[idx]);

                    char reply[BUFFER_SIZE];
                    snprintf(reply, sizeof(reply), "LOGIN_SUCCESS %s %d\n", CHAT_SERVER_IP, CHAT_SERVER_PORT);
                    send(client_sock, reply, strlen(reply), 0);

                    printf("Login success: %s (%s:%d)\n", users[idx].username, users[idx].ip, users[idx].port);
                }
            }
        } else {
            send(client_sock, "UNKNOWN_COMMAND\n", strlen("UNKNOWN_COMMAND\n"), 0);
        }

        close(client_sock);
    }

    close(server_sock);
    return 0;
}