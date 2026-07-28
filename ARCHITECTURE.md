# Architecture

How the client and server are built and what happens when you run a command.
The diagrams are [Mermaid](https://mermaid.js.org/) and render on GitHub.

- [System overview](#system-overview)
- [Wire protocol](#wire-protocol)
- [Server](#server)
- [Client](#client)
- [Execution flows](#execution-flows)
- [Source map](#source-map)

## System overview

```mermaid
flowchart LR
    subgraph C1["Client terminal"]
        U1["user types commands"] --> CL1["client"]
    end
    subgraph C2["Client terminal"]
        U2["user types commands"] --> CL2["client"]
    end
    CL1 -- "TCP :5050 framed messages" --> S
    CL2 -- "TCP :5050 framed messages" --> S
    subgraph S["server process"]
        EP["epoll thread"] --> POOL["thread pool, 4 workers"]
        POOL --> OPS["command handlers"]
    end
    OPS --> FS[("data/&lt;user&gt;/ per-user files")]
    OPS --> UF[("users.txt salted hashes")]
```

One server process serves many clients. Each client is a plain terminal program
with one TCP connection. All state that matters (files, accounts) lives on the
server.

## Wire protocol

Every message, in both directions, is a frame (`common.c`):

```
+---------+----------------------+------------------+
| type 1B | length 4B (big-end.) | payload 0-64 KB  |
+---------+----------------------+------------------+
```

TCP is a byte stream, so the length prefix is what lets each side tell where one
message ends. `send_all`/`recv_all` loop until every byte has moved.

| Type     | Direction        | Meaning                                        |
|----------|------------------|------------------------------------------------|
| `REQ`    | client -> server | one command line as text, e.g. `mkdir docs`   |
| `DATA`   | both             | a chunk of file or listing bytes (up to 16 KB) |
| `END`    | client -> server | upload finished normally                       |
| `CANCEL` | client -> server | stop the current transfer                      |
| `OK`     | server -> client | final frame: success, optional message         |
| `ERR`    | server -> client | final frame: failure, message                  |

A server reply is always zero or more `DATA` frames followed by exactly one
`OK` or `ERR`. The client can therefore read until it sees one of those two.

## Server

```mermaid
flowchart TB
    subgraph proc["server process"]
        direction TB
        L["listening socket"]
        EP["epoll thread<br/>(server.c: serve)"]
        Q["job queue<br/>mutex + condvar<br/>(pool.c)"]
        subgraph W["worker threads x4"]
            W1["worker"]
            W2["worker"]
            W3["worker"]
            W4["worker"]
        end
        H["handle_conn<br/>read one frame, dispatch"]
        O["ops_handle<br/>login gate + command table<br/>(ops.c)"]
        A["auth<br/>(auth.c, sha256.c)"]
    end
    L -- "new connection: accept" --> EP
    EP -- "fd readable: submit conn" --> Q
    Q --> W
    W --> H --> O
    O --> A
    O --> FS[("data/&lt;user&gt;/")]
    A --> UF[("users.txt")]
    H -. "re-arm fd with EPOLLONESHOT" .-> EP
```

**Concurrency model.** The epoll thread never touches files. When a client
socket becomes readable it is put on a queue and one of 4 workers takes it.
Client sockets are registered with `EPOLLONESHOT`, which switches the fd off in
epoll the moment it fires. The fd only comes back when the worker finishes and
re-arms it. This gives two properties:

- A connection is owned by exactly one worker at a time, so its state
  (`struct conn`: logged-in user, working directory) needs no locks.
- A slow transfer occupies one worker, not the whole server. Sockets have a 30
  second send/receive timeout so a stalled client cannot hold a worker forever.

**Request handling** (`ops_handle`): split the line into command and arguments;
only `login` is allowed before authentication; otherwise look the command up in
a table and call its handler. Every path argument goes through `resolve()`
before it touches the disk.

```mermaid
flowchart TD
    A["path argument from user"] --> B{"starts with /?"}
    B -- yes --> C["start from user's root"]
    B -- no --> D["start from current directory"]
    C --> E["walk components"]
    D --> E
    E --> F{"component"}
    F -- "." --> E
    F -- ".." --> G{"already at root?"}
    G -- yes --> X["reject: path outside your home"]
    G -- no --> H["drop last component"] --> E
    F -- "name" --> I["append"] --> E
    E -- "done" --> J["data/&lt;user&gt; + logical path"]
```

The check is lexical (not `realpath`) because `touch`, `mkdir` and `put` target
paths that do not exist yet. That is safe only because users cannot create
symlinks.

## Client

```mermaid
flowchart TB
    subgraph cl["client process"]
        direction TB
        M["main<br/>parse args, connect, install SIGINT handler"]
        SH["shell loop<br/>prompt, read line"]
        LG["login<br/>hidden password, up to 3 tries"]
        RQ["request<br/>send REQ, read_reply"]
        DL["download<br/>get: reply saved to a local file"]
        UL["upload<br/>put: stream local file as DATA"]
        RR["read_reply<br/>print DATA, stop at OK/ERR"]
        PW["read_password<br/>termios: echo off, print *"]
    end
    M -- "login &lt;user&gt; given" --> LG
    M --> SH
    SH -- "login" --> LG
    SH -- "get" --> DL
    SH -- "put" --> UL
    SH -- "anything else" --> RQ
    LG --> PW
    LG --> RQ
    DL --> RQ
    UL --> RQ
    RQ --> RR
    SH -- "exit or Ctrl+D" --> Z["close socket, exit 0"]
```

The client does no command parsing beyond `login`, `get`, `put` and `exit`: every
other line is sent to the server verbatim and the server decides what it means.

**Ctrl+C.** The SIGINT handler only sets a flag and is installed without
`SA_RESTART`, so a blocking read returns instead of resuming.

| Where Ctrl+C lands          | What happens                                           |
|-----------------------------|--------------------------------------------------------|
| at the prompt               | prompt is redrawn, client keeps running                |
| in the password prompt      | login attempt is abandoned, back at the prompt         |
| while waiting for a reply   | client sends `CANCEL`, then reads to the final frame   |
| while uploading             | client stops reading the file, sends `CANCEL` not `END`|

The flag is only checked between frames. Abandoning a half-read frame would
leave the stream out of sync, so the client always finishes the exchange.

## Execution flows

### Startup and login

```mermaid
sequenceDiagram
    actor U as User
    participant C as client
    participant E as server epoll thread
    participant W as worker
    U->>C: ./client login alice
    C->>E: TCP connect
    E->>E: accept, set timeouts, add fd (EPOLLONESHOT)
    C->>U: Password: (echo off, shows *)
    U->>C: password
    C->>E: REQ "login alice <password>"
    E->>W: fd readable, queue connection
    W->>W: auth_check: salt + SHA-256 vs users.txt
    alt correct
        W-->>C: OK "welcome alice"
        W->>W: logged_in = 1, cwd = /
    else wrong
        W-->>C: ERR "invalid username or password"
        C->>U: retry, up to 3 times
    end
    W->>E: re-arm fd
```

### An ordinary command (`mkdir docs`)

```mermaid
sequenceDiagram
    participant C as client
    participant E as epoll thread
    participant W as worker
    participant D as data/alice/
    C->>E: REQ "mkdir docs"
    E->>W: submit connection
    W->>W: logged in? resolve("docs")
    W->>D: mkdir data/alice/docs
    W-->>C: OK
    W->>E: re-arm fd
    C->>C: print result, show prompt
```

### Download (`get report.txt`)

```mermaid
sequenceDiagram
    participant C as client
    participant W as server worker
    participant D as data/alice/
    C->>W: REQ "get report.txt"
    W->>D: open, check it is a regular file
    loop 16 KB chunks
        D-->>W: read chunk
        W-->>C: DATA chunk
        W->>W: non-blocking peek for CANCEL
        C->>C: append to local report.txt
    end
    W-->>C: OK
    Note over C: if ERR instead, the partial local file is deleted
```

### Upload (`put notes.txt`)

```mermaid
sequenceDiagram
    participant C as client
    participant W as server worker
    participant D as data/alice/
    C->>C: open local notes.txt
    C->>W: REQ "put notes.txt"
    W->>D: create notes.txt.part&lt;fd&gt;
    W-->>C: OK (ready)
    loop 16 KB chunks
        C->>W: DATA chunk
        W->>D: write to .part file
    end
    C->>W: END
    W->>D: rename .part to notes.txt
    W-->>C: OK "uploaded /notes.txt"
```

The data goes to a temporary file and is renamed at the end, so other commands
never see a half-written file and a failed upload leaves the old file intact.

### Cancelling a transfer with Ctrl+C

```mermaid
sequenceDiagram
    actor U as User
    participant C as client
    participant W as server worker
    C->>W: REQ "get big.bin"
    W-->>C: DATA, DATA, DATA ...
    U->>C: Ctrl+C
    Note over C: handler sets flag, read returns
    C->>W: CANCEL
    W->>W: sees CANCEL between chunks, stops
    W-->>C: ERR "cancelled"
    C->>C: delete partial big.bin, show prompt
    Note over C,W: same connection, still logged in
```

If the transfer finishes just before `CANCEL` arrives, the server receives it
where a request is expected and ignores it.

### Connection lifecycle

```mermaid
stateDiagram-v2
    [*] --> Connected: accept
    Connected --> Authenticated: login OK
    Connected --> Connected: login failed, other commands rejected
    Authenticated --> Authenticated: commands
    Authenticated --> Closed: client exit or error
    Connected --> Closed: client exit or error
    Closed --> [*]: server closes fd, removes any .part file
```

## Source map

| File                    | Role                                                       |
|-------------------------|------------------------------------------------------------|
| `common.[ch]`           | frame protocol, `send_all`/`recv_all`, hidden password read|
| `client.c`              | prompt loop, login, get/put, Ctrl+C handling               |
| `server.c`              | epoll loop, accept, `handle_conn`, timestamped log         |
| `pool.[ch]`             | thread pool: queue, mutex, condition variable              |
| `ops.c`                 | command table, path resolution, all file commands          |
| `auth.[ch]`, `sha256.*` | users file, salted hashing, `adduser`                      |
| `tests/run.sh`          | end-to-end tests against real binaries                     |
