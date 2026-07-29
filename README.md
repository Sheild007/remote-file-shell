# Remote file shell

A terminal client and a multi-client server, written in C, that let you log in
over the network and manage your own files and folders on the server: create,
read, update and delete them, and upload or download files.

```
$ ./client login alice
Password: ******
welcome alice
alice> mkdir reports
alice> cd reports
alice> put summary.txt
uploaded /reports/summary.txt
alice> ls
-       1204 2026-12-10 14:32 summary.txt
alice> write todo.txt buy milk
alice> cat todo.txt
buy milk
alice> get summary.txt
alice> exit
```

## What it is

Think of it as a tiny, private file server with a shell on top:

- **One account, one private space.** Every user has their own directory on the
  server and can see nothing outside it. Paths like `../bob` are rejected.
- **Log in like on Linux.** The password prompt is hidden (shown as `*`), and
  passwords are stored salted and hashed, never in plain text.
- **Many people at once.** The server handles all connected clients
  concurrently, and a large transfer by one user does not slow others down.
- **Safe to interrupt.** Ctrl+C cancels a running upload or download instead of
  killing your session, and never leaves half-written files behind.

It is built using only the C standard library plus the POSIX/Linux system
calls needed for networking (sockets, `epoll`, threads, `termios`). There are
no third-party dependencies.

## Why it is interesting

This project is a compact, readable example of how a real network server is
put together:

| Topic                  | How it is done here                                              |
|------------------------|------------------------------------------------------------------|
| Many clients           | one `epoll` loop watches every connection                        |
| Slow work              | a fixed thread pool does file I/O so the loop is never blocked   |
| TCP is a byte stream   | length-prefixed frames, with loops for partial reads and writes  |
| Large files            | streamed in 16 KB chunks, so memory use stays constant           |
| Untrusted input        | usernames and paths are validated; no escape from your directory |
| Interrupted transfers  | cancel protocol keeps the connection usable afterwards           |

See [ARCHITECTURE.md](ARCHITECTURE.md) for diagrams of the client, the server
and the execution flow of each command.

## Usage

### 1. Create an account and start the server

Run these in the directory where the server should keep `users.txt` and
`data/`:

```
./server adduser alice     # asks for a password
./server                   # listens on port 5050
```

The server prints a timestamped line for logins and uploads.

### 2. Connect

Either form works:

```
./client                   # then type:  login alice
./client login alice       # shortcut, goes straight to the password prompt
```

Three wrong passwords end the login attempt. Before you log in, every command
except `login` is refused.

### 3. Commands

| Command                 | What it does                                        |
|-------------------------|-----------------------------------------------------|
| `pwd`                   | show the current remote directory                   |
| `cd [dir]`              | change directory (no argument goes to your root)    |
| `ls [path]`             | list entries with type, size and modified time      |
| `mkdir <path>`          | create a directory                                  |
| `rmdir <path>`          | remove an empty directory                           |
| `touch <path>`          | create an empty file, or refresh its timestamp      |
| `rm <path>`             | delete a file                                       |
| `mv <src> <dst>`        | rename or move; moves into `dst` if it is a folder  |
| `cat <file>`            | print a file                                        |
| `write <file> <text>`   | replace the file's content with the text            |
| `get <file>`            | download into your current local directory          |
| `put <file>`            | upload a local file into the current remote folder  |
| `exit`                  | quit the client                                     |

Notes:

- A leading `/` means the root of **your** space, not the server's filesystem.
- `get` and `put` overwrite an existing file of the same name.
- File names cannot contain spaces.
- `put` takes the local file's name; `put /home/me/a.txt` stores `a.txt`.

### Ctrl+C

Ctrl+C never quits the client.

- At the prompt, it redraws the prompt.
- In the password prompt, it cancels the login.
- During `get` or `put`, it cancels that transfer. A half-downloaded local file
  or a half-uploaded remote file is deleted, and you stay logged in.

Use `exit` (or Ctrl+D) to leave.

## Install and build

Requirements: Linux, `gcc`, `make`. Nothing else.

```
make              # builds ./client and ./server
make clean
tests/run.sh      # end-to-end tests; needs port 5050 free
```

## Project layout

```
client.c        prompt loop, login, get/put, Ctrl+C handling
server.c        epoll loop, accepting clients, logging
pool.[ch]       thread pool
ops.c           all file commands and safe path handling
auth.[ch]       accounts and password checking
sha256.[ch]     SHA-256 used for password hashing
common.[ch]     frame protocol shared by client and server, hidden password input
tests/run.sh    end-to-end test suite
```

Runtime files created next to the server: `users.txt` (accounts) and
`data/<user>/` (each user's files). Both are git-ignored.

## Limitations

- The client connects to `127.0.0.1` and the port (5050) is fixed in
  `common.h`; change them there to use another machine or port.
- Traffic is not encrypted. Use it on a trusted network or through a tunnel.
- Passwords use one round of salted SHA-256, which is weaker than purpose-built
  password hashes such as bcrypt or argon2.
- A transfer occupies one of the 4 worker threads for its duration, so four
  simultaneous stalled clients can hold up others until their 30 second
  timeout.
