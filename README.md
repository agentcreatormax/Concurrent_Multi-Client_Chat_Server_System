# Multi-Client Chat Server System
- Fork-based server
- Thread-based server
- Select-based (non-blocking) server

The system also includes:

- Discovery & authentication server
- Chat Servers of 3 kinds 
- TCP client
- Benchmarking scripts
- Performance plots (latency, memory, CPU)

# System Architecture Overview

The system contains four main components.

```
Client
   |
   |  (REGISTER / LOGIN)
   v
Discovery Server
   |
   |  Gives the mapping to the server to username requested
   v
Client
   |
   |  LOGIN_SUCCESS 
   v
Chat Server
   |
   |  messages
   v
Other Clients
```

### Components

**Discovery Server**
- Handles registration and login
- Stores user credentials

**Chat Servers**
- fork_server
- thread_server
- select_server

**TCP Client**
- User interface
- Sends chat commands

**Benchmark Scripts**
- Measure latency
- Measure memory
- Measure CPU usage
- Generate plots

---

# Protocol Specification

## Discovery Server Protocol

Client → Discovery
--> when we run the executable it asks for either we want to REGISTER or LOGIN

REGISTER username password
LOGIN username password

Server → Client

REGISTER_SUCCESS
REGISTER_FAIL
LOGIN_SUCCESS <chat_ip> <chat_port>
LOGIN_FAIL
USER_NOT_FOUND


## Chat Server Protocol

Client → Server

-->these are the msgs taht client sends to server 
LOGIN <username>
BROADCAST <message>
PRIVATE <user> <message>
ACTIVE_USERS
SET_STATUS <status>
STATUS <user>
HISTORY
DISCONNECT

Server → Client examples

Broadcast from Alice: hello
From Bob: hi
Active Users: 3
1. Nithin
2. ek
3. ved


## Discovery Server Implementation

The discovery server manages authentication.

system calls used:

socket()
bind()
listen()
accept()
recv()
send()

Example initialization:

```c
server_sock = socket(AF_INET, SOCK_STREAM, 0);
bind(server_sock, ...);
listen(server_sock, 10);
```

When login succeeds:

LOGIN_SUCCESS 127.0.0.1 8080

The client then connects to the chat server.

---

# TCP Client Implementation

The TCP client performs three tasks.

### 1. Authentication

User enters:

REGISTER or LOGIN
username
password

Client sends request to discovery server.

### 2. Connect to Chat Server

After login success the client connects to the chat server and sends:

LOGIN <username>

### 3. Interactive Commands

The client supports commands:

BROADCAST <message>         :   a client sends msg to all other clients
PRIVATE <user> <message>    :   private msg to specified client
ACTIVE_USERS                :   no.of active users
SET_STATUS                  :   away/busy/available
STATUS <user>               :   get status
HISTORY                     :   gets all the history
DISCONNECT                  :   disconnects from server

The client uses **select()** to monitor:

stdin
chat server socket

This allows sending commands and receiving messages simultaneously.

---

# Chat Server Implementations

# Fork Server

### Concept

Each client is handled by a **separate process**.

Parent Process
   |
   |-- Child Process (Client 1)
   |-- Child Process (Client 2)
   |-- Child Process (Client 3)

### Workflow

1. Parent accepts connection
2. Parent creates pipe
3. Parent forks child
4. Child handles client
5. Child writes messages through pipe (pipefd[1])
6. Parent reades messages through pipe (pipefd[0])
7. Parent distributes messages

### Parent Monitoring

The parent uses select() to monitor wheather the request is from server socket or pipes from children
This allows receiving messages from multiple child processes.

# Thread Server

### Concept

Each client runs in a **separate thread**.

Main Thread
   |
   |-- Thread Client1
   |-- Thread Client2
   |-- Thread Client3

### Workflow

1. Server accepts connection
2. Creates thread
3. Thread handles client messages

Example:

```c
pthread_create(&tid,NULL,client_thread,arg);
```

### Shared Memory Problem

Threads share memory clients[], history[]
Multiple threads modifying the same structure can cause **race conditions** so we use mutexes.

### Mutex Protection

Critical sections are protected using mutex locks.

pthread_mutex_lock(&clients_mutex)
update clients[]
pthread_mutex_unlock(&clients_mutex)

This ensures only one thread modifies shared data at a time.

# Select Server

### Concept

Single process, single thread.
Concurrency achieved using **I/O multiplexing**.

select() is used here again to distinguise between incoming textmseges from clients and sending msges to other clients (it waits till one of them is ready)

it puts all the sockets into readfds file descriptors. Every client is given a number fd number
The server monitors multiple sockets simultaneously.


### Event Loop

The server monitors:

server_socket
client_socket1
client_socket2
client_socket3

Example:

```c
FD_SET(server_sock,&readfds);
FD_SET(client_sock,&readfds);
select(maxfd+1,&readfds,NULL,NULL,NULL);
```

# Example Simulation

Three users:
Alice
Bob
Carol

### Step 1 — Login / Register

Register
Gives the details to the discovery_server the text file which contains all the users, its passwords, IP address and port number 

Alice logs in.
Client → Discovery : LOGIN Alice pass
Discovery → Client : LOGIN_SUCCESS 127.0.0.1 8080

Client connects to chat server.

### Step 2 — Chat Login

Client sends: LOGIN Alice
Server adds Alice to clients list.

### Step 3 — Broadcast

Alice sends: BROADCAST hello everyone
Fork server: child → pipe → parent → send
Thread server: thread sends to clients[]
Select server: main loop sends to sockets
Bob and Carol receive: Broadcast from Alice: hello everyone

### Step 4 — Private Message

Bob sends: PRIVATE Alice hi
Server finds Alice's socket and sends message.

### Step 5 — Active Users

Carol sends: ACTIVE_USERS

Server returns:
Active Users: 3
1. Alice
2. Bob
3. Carol

### Step 6 — Disconnect

Bob sends: DISCONNECT
Server removes Bob from client list.

### Step 7 — Set Status

Bob sends: Set_STATUS busy
Server returns: Bob status set to busy

### Step 8 — Set Status

Alice sends: STATUS Bob
Server returns: busy (since we set it to busy just before it eles we get away, bcz we take that as default)

### Step 9 — History

Carol sends: HISTORY
Server returns: all the exchange of msges from Carol or to Carol with Timestamp

# Benchmark Methodology

Benchmark script: scripts/latency_mem_test.py
Two tests were performed.-> latency and mem usage


# Latency Test

10 clients:
Each client sends probe messages.

Example:
BROADCAST BENCH_1234
Receivers measure time difference.
Latency formula: latency = receive_time - send_time
Total samples collected: 10 × 9 × rounds

# Stress Test

Clients: 10
Number of clients increases: 1 -> 10

Metrics measured:
                VmRSS memory
                PSS memory
                CPU usage

# Plot Generation

Plots generated using: plot_results.py

Graphs produced:
- Latency comparison
- Memory VmRSS
- Memory PSS
- CPU usage

Stored in: metrics/plots/

# Performance Analysis

## Latency

Non-blocking server shows **lowest latency**.
Reason:
- no thread scheduling
- no process creation
- event-driven architecture
Fork server has higher tail latency due to process overhead.

## Memory (VmRSS)

Fork server increases rapidly because:
each client = separate process
Thread server grows moderately.
Select server uses minimal memory.

## PSS Memory

Thread server uses shared memory efficiently.
Fork server duplicates memory pages.
Select server remains stable.

## CPU Usage

Thread server CPU increases due to:
thread scheduling
mutex locking

Select server remains relatively low.
Fork server spikes due to process management overhead.

# Potential Optimizations

1. Replace select() with: epoll for better scalability.
2. Use thread pools instead of thread-per-client.
3. Reduce mutex contention using read-write locks.
4. Implement binary message protocol.

# Running the Project

From the socket-prgramming/

Compile: make all
Run benchmark: bash scripts/run_tests.sh
Quick test: bash scripts/run_tests.sh --quick
Results generated in:
                    metrics/
                    metrics/plots/
                    summary_report.txt
