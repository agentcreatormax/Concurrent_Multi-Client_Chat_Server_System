// tcp_client.c
// Connects to discovery server (REGISTER/LOGIN), then to chat server.
// Supports: BROADCAST, PRIVATE, ACTIVE_USERS, SET_STATUS, STATUS, DISCONNECT

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <errno.h>

#define DISCOVERY_IP "127.0.0.1"
#define DISCOVERY_PORT 9090
#define BUFFER_SIZE 2048

int connect_to_server(const char *ip, int port) {
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) { perror("socket"); exit(EXIT_FAILURE); }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) <= 0) { perror("inet_pton"); close(sock); exit(EXIT_FAILURE); }
    if (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) { perror("connect"); close(sock); exit(EXIT_FAILURE); }
    return sock;
}

int main(void) {
    char mode[32], username[100], password[100], buf[BUFFER_SIZE];

    printf("REGISTER or LOGIN: ");
    if (!fgets(mode, sizeof(mode), stdin)) return 0;
    mode[strcspn(mode, "\r\n")] = '\0';

    printf("Username: ");
    if (!fgets(username, sizeof(username), stdin)) return 0;
    username[strcspn(username, "\r\n")] = '\0';

    printf("Password: ");
    if (!fgets(password, sizeof(password), stdin)) return 0;
    password[strcspn(password, "\r\n")] = '\0';

    /* contact discovery server */
    int dsock = -1;
    if ((dsock = socket(AF_INET, SOCK_STREAM, 0)) < 0) { perror("socket"); return 1; }
    struct sockaddr_in daddr;
    memset(&daddr, 0, sizeof(daddr)); daddr.sin_family = AF_INET; daddr.sin_port = htons(DISCOVERY_PORT);
    inet_pton(AF_INET, DISCOVERY_IP, &daddr.sin_addr);
    if (connect(dsock, (struct sockaddr *)&daddr, sizeof(daddr)) < 0) {
        perror("Discovery server connection failed");
        close(dsock);
        return 1;
    }

    snprintf(buf, sizeof(buf), "%s %s %s\n", mode, username, password);
    send(dsock, buf, strlen(buf), 0);

    int r = recv(dsock, buf, sizeof(buf)-1, 0);
    if (r <= 0) { printf("Discovery closed connection\n"); close(dsock); return 1; }
    buf[r] = '\0';
    close(dsock);

    if (strncasecmp(buf, "REGISTER_SUCCESS", 16) == 0) {
        printf("Registration successful. Now LOGIN to connect to chat.\n");
        return 0;
    }
    if (strncasecmp(buf, "REGISTER_FAIL", 13) == 0) {
        printf("Registration failed (user exists)\n");
        return 0;
    }
    if (strncasecmp(buf, "USER_NOT_FOUND", 14) == 0) {
        printf("Login failed: user not registered\n");
        return 0;
    }
    if (strncasecmp(buf, "LOGIN_FAIL", 10) == 0) {
        printf("Login failed: wrong password\n");
        return 0;
    }
    if (strncasecmp(buf, "LOGIN_SUCCESS", 13) != 0) {
        printf("Unexpected reply from discovery: %s\n", buf);
        return 0;
    }

    /* LOGIN_SUCCESS <chat_ip> <chat_port> */
    char chat_ip[64]; int chat_port = 0;
    if (sscanf(buf, "LOGIN_SUCCESS %63s %d", chat_ip, &chat_port) != 2) {
        fprintf(stderr, "Malformed LOGIN_SUCCESS reply\n"); return 1;
    }

    int csock = connect_to_server(chat_ip, chat_port);
    /* send LOGIN to chat server */
    snprintf(buf, sizeof(buf), "LOGIN %s\n", username);
    send(csock, buf, strlen(buf), 0);

    printf("Connected to chat server as %s\n", username);
    printf("Commands: BROADCAST <msg>, PRIVATE <user> <msg>, ACTIVE_USERS, SET_STATUS, STATUS <user>, DISCONNECT, Bye\n");

    fd_set readfds;
    while (1) {
        FD_ZERO(&readfds);
        FD_SET(STDIN_FILENO, &readfds);
        FD_SET(csock, &readfds);
        int maxfd = csock > STDIN_FILENO ? csock : STDIN_FILENO;
        if (select(maxfd + 1, &readfds, NULL, NULL, NULL) < 0) {
            if (errno == EINTR) continue;
            perror("select"); break;
        }

        if (FD_ISSET(STDIN_FILENO, &readfds)) {
            if (!fgets(buf, sizeof(buf), stdin)) break;
            /* trim newline */
            buf[strcspn(buf, "\r\n")] = '\0';

            if (strcmp(buf, "SET_STATUS") == 0) {
                char st[64];
                printf("Enter status (available / busy / away): ");
                if (!fgets(st, sizeof(st), stdin)) break;
                st[strcspn(st, "\r\n")] = '\0';
                char out[128];
                snprintf(out, sizeof(out), "SET_STATUS %s\n", st);
                send(csock, out, strlen(out), 0);
                continue;
            }

            /* send line with newline */
            char out2[BUFFER_SIZE];
            snprintf(out2, sizeof(out2), "%s\n", buf);
            send(csock, out2, strlen(out2), 0);

            if (strncmp(buf, "DISCONNECT", 10) == 0 || strncmp(buf, "Bye", 3) == 0) {
                break;
            }
        }

        if (FD_ISSET(csock, &readfds)) {
            int bytes = recv(csock, buf, sizeof(buf)-1, 0);
            if (bytes <= 0) { printf("Chat server disconnected\n"); break; }
            buf[bytes] = '\0';
            printf("%s", buf);
            fflush(stdout);
        }
    }

    close(csock);
    printf("Client exiting.\n");
    return 0;
}