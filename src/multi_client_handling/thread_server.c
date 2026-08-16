// thread_server.c
// Thread-based chat server
// Supports: LOGIN, BROADCAST, PRIVATE, ACTIVE_USERS, SET_STATUS, STATUS, HISTORY

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <signal.h>
#include <errno.h>
#include <time.h>

#define BUFFER_SIZE 2048
#define MAX_CLIENTS 200
#define MAX_HISTORY 5000

static int PORT = 8080;   // default, overridden by argv

typedef struct {
    char username[100];
    char ip[INET_ADDRSTRLEN];
    int port;
    int socket;
    int active;
    char status[32];
} ClientInfo;

typedef struct {
    time_t ts;
    char type[16];
    char from[100];
    char to[100];
    char msg[BUFFER_SIZE];
} HistoryEntry;

static ClientInfo clients[MAX_CLIENTS];
static int client_count = 0;

static HistoryEntry history_arr[MAX_HISTORY];
static int history_count = 0;

pthread_mutex_t clients_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t history_mutex = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    int sock;
    struct sockaddr_in addr;
} thread_arg_t;

void add_history(const char *type,const char *from,const char *to,const char *msg)
{
    pthread_mutex_lock(&history_mutex);

    HistoryEntry *h = &history_arr[history_count % MAX_HISTORY];
    h->ts = time(NULL);

    snprintf(h->type,sizeof(h->type),"%s",type);
    snprintf(h->from,sizeof(h->from),"%s",from);
    snprintf(h->to,sizeof(h->to),"%s",to);
    snprintf(h->msg,sizeof(h->msg),"%s",msg);

    history_count++;

    pthread_mutex_unlock(&history_mutex);
}

int find_user_index_locked(const char *username)
{
    for(int i=0;i<MAX_CLIENTS;i++)
        if(clients[i].active && strcmp(clients[i].username,username)==0)
            return i;
    return -1;
}

int add_client(const char *username,int sock,struct sockaddr_in *peer)
{
    pthread_mutex_lock(&clients_mutex);

    int idx=-1;

    for(int i=0;i<MAX_CLIENTS;i++)
        if(!clients[i].active){idx=i;break;}

    if(idx==-1){pthread_mutex_unlock(&clients_mutex);return -1;}

    snprintf(clients[idx].username,sizeof(clients[idx].username),"%.99s",username);

    inet_ntop(AF_INET,&peer->sin_addr,clients[idx].ip,sizeof(clients[idx].ip));
    clients[idx].port=ntohs(peer->sin_port);

    clients[idx].socket=sock;
    clients[idx].active=1;

    strcpy(clients[idx].status,"away");

    client_count++;

    pthread_mutex_unlock(&clients_mutex);

    return idx;
}

void remove_client(int idx)
{
    pthread_mutex_lock(&clients_mutex);

    if(clients[idx].active)
    {
        close(clients[idx].socket);
        clients[idx].active=0;
        clients[idx].username[0]='\0';
        client_count--;
    }

    pthread_mutex_unlock(&clients_mutex);
}

void send_to_sock(int sock,const char *msg)
{
    send(sock,msg,strlen(msg),0);
}

void broadcast_from(const char *sender,const char *msg)
{
    pthread_mutex_lock(&clients_mutex);

    char out[BUFFER_SIZE];
    snprintf(out,sizeof(out),"Broadcast from %.99s: %.1023s\n",sender,msg);

    for(int i=0;i<MAX_CLIENTS;i++)
        if(clients[i].active && strcmp(clients[i].username,sender)!=0)
            send_to_sock(clients[i].socket,out);

    pthread_mutex_unlock(&clients_mutex);

    add_history("BROADCAST",sender,"ALL",msg);
}

void send_private(const char *sender,const char *target,const char *msg)
{
    pthread_mutex_lock(&clients_mutex);

    int idx=find_user_index_locked(target);

    if(idx==-1)
    {
        int sidx=find_user_index_locked(sender);
        if(sidx!=-1)
            send_to_sock(clients[sidx].socket,"User not online\n");

        pthread_mutex_unlock(&clients_mutex);
        return;
    }

    char out[BUFFER_SIZE];
    snprintf(out,sizeof(out),"From %.99s: %.1023s\n",sender,msg);

    send_to_sock(clients[idx].socket,out);

    pthread_mutex_unlock(&clients_mutex);

    add_history("PRIVATE",sender,target,msg);
}

void send_active_users(const char *requester)
{
    pthread_mutex_lock(&clients_mutex);

    int ridx=find_user_index_locked(requester);
    if(ridx==-1){pthread_mutex_unlock(&clients_mutex);return;}

    char out[BUFFER_SIZE];

    snprintf(out,sizeof(out),"Active Users: %d\n",client_count);
    send_to_sock(clients[ridx].socket,out);

    int n=1;

    for(int i=0;i<MAX_CLIENTS;i++)
        if(clients[i].active)
        {
            snprintf(out,sizeof(out),"%d. %.99s\n",n++,clients[i].username);
            send_to_sock(clients[ridx].socket,out);
        }

    pthread_mutex_unlock(&clients_mutex);
}

void send_history_to(const char *requester)
{
    pthread_mutex_lock(&clients_mutex);

    int ridx=find_user_index_locked(requester);
    if(ridx==-1){pthread_mutex_unlock(&clients_mutex);return;}

    int sock=clients[ridx].socket;

    pthread_mutex_unlock(&clients_mutex);

    pthread_mutex_lock(&history_mutex);

    for(int i=0;i<history_count && i<MAX_HISTORY;i++)
    {
        HistoryEntry *h=&history_arr[i];

        if(strcmp(h->to,"ALL")==0 ||
           strcmp(h->from,requester)==0 ||
           strcmp(h->to,requester)==0)
        {
            char line[BUFFER_SIZE];

            struct tm tm;
            localtime_r(&h->ts,&tm);

            char ts[64];
            strftime(ts,sizeof(ts),"%Y-%m-%d %H:%M:%S",&tm);

            snprintf(line,sizeof(line),
                     "%s -> %s -> from:%s to:%s -> %s\n",
                     ts,h->type,h->from,h->to,h->msg);

            send(sock,line,strlen(line),0);
        }
    }

    pthread_mutex_unlock(&history_mutex);
}

void *client_thread(void *arg)
{
    thread_arg_t *t=(thread_arg_t*)arg;

    int sock=t->sock;
    struct sockaddr_in addr=t->addr;

    free(t);

    char buffer[BUFFER_SIZE];

    int bytes=recv(sock,buffer,sizeof(buffer)-1,0);
    if(bytes<=0){close(sock);return NULL;}

    buffer[bytes]='\0';

    if(strncmp(buffer,"LOGIN ",6)!=0)
    {
        close(sock);
        return NULL;
    }

    char username[100];
    snprintf(username,sizeof(username),"%.99s",buffer+6);

    int idx=add_client(username,sock,&addr);

    if(idx==-1)
    {
        send(sock,"Server full\n",12,0);
        close(sock);
        return NULL;
    }

    printf("User Connected: %s (%s:%d)\n",
           clients[idx].username,
           clients[idx].ip,
           clients[idx].port);

    while(1)
    {
        bytes=recv(sock,buffer,sizeof(buffer)-1,0);

        if(bytes<=0)
        {
            printf("Connection closed for %s\n",username);
            remove_client(idx);
            break;
        }

        buffer[bytes]='\0';

        if(strncmp(buffer,"BROADCAST ",10)==0)
            broadcast_from(username,buffer+10);

        else if(strncmp(buffer,"PRIVATE ",8)==0)
        {
            char target[100];
            char msg[BUFFER_SIZE];

            sscanf(buffer+8,"%99s %[^\n]",target,msg);

            send_private(username,target,msg);
        }

        else if(strncmp(buffer,"ACTIVE_USERS",12)==0)
            send_active_users(username);

        else if(strncmp(buffer,"SET_STATUS ",11)==0)
        {
            char status[32];

            sscanf(buffer+11,"%31s",status);

            pthread_mutex_lock(&clients_mutex);

            int idx2=find_user_index_locked(username);

            if(idx2!=-1)
                snprintf(clients[idx2].status,sizeof(clients[idx2].status),"%s",status);

            pthread_mutex_unlock(&clients_mutex);
        }

        else if(strncmp(buffer,"STATUS ",7)==0)
        {
            char target[100];

            sscanf(buffer+7,"%99s",target);

            pthread_mutex_lock(&clients_mutex);

            int ridx=find_user_index_locked(username);
            int tidx=find_user_index_locked(target);

            if(ridx!=-1)
            {
                char out[128];

                if(tidx==-1)
                    snprintf(out,sizeof(out),"User not online\n");
                else
                    snprintf(out,sizeof(out),"%s status: %s\n",target,clients[tidx].status);

                send_to_sock(clients[ridx].socket,out);
            }

            pthread_mutex_unlock(&clients_mutex);
        }

        else if(strncmp(buffer,"HISTORY",7)==0)
            send_history_to(username);

        else
            broadcast_from(username,buffer);
    }

    return NULL;
}

int main(int argc,char *argv[])
{
    signal(SIGPIPE,SIG_IGN);

    if(argc>=3)
        PORT=atoi(argv[2]);

    int server_sock=socket(AF_INET,SOCK_STREAM,0);

    int opt=1;
    setsockopt(server_sock,SOL_SOCKET,SO_REUSEADDR,&opt,sizeof(opt));

    struct sockaddr_in server_addr;

    memset(&server_addr,0,sizeof(server_addr));

    server_addr.sin_family=AF_INET;
    server_addr.sin_addr.s_addr=INADDR_ANY;
    server_addr.sin_port=htons(PORT);

    if(bind(server_sock,(struct sockaddr*)&server_addr,sizeof(server_addr))<0)
    {
        perror("bind");
        exit(1);
    }

    if(listen(server_sock,10)<0)
    {
        perror("listen");
        exit(1);
    }

    printf("Thread server running on port %d\n",PORT);

    while(1)
    {
        struct sockaddr_in peer;
        socklen_t alen=sizeof(peer);

        int client_sock=accept(server_sock,(struct sockaddr*)&peer,&alen);

        if(client_sock<0)continue;

        thread_arg_t *arg=malloc(sizeof(thread_arg_t));
        arg->sock=client_sock;
        arg->addr=peer;

        pthread_t tid;

        pthread_create(&tid,NULL,client_thread,arg);
        pthread_detach(tid);
    }

    return 0;
}