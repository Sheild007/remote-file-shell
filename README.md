# Remote file shell

A small terminal client and server in C. Log in over TCP, then manage your own
files and folders on the server and move files back and forth.

## Why

The server handles many clients at once with one `epoll` loop and a fixed
thread pool, so a slow transfer never blocks anyone else. Each user is confined
to their own directory under `data/<user>/`.

## Usage

Start the server (from the directory where `users.txt` and `data/` should live):

    ./server adduser alice     # prompts for a password, once per account
    ./server                   # listens on port 5050

Connect either way:

    ./client                   # then type: login alice
    ./client login alice

The password is typed hidden (shown as `*`). Three wrong tries fail the login.

| Command                 | Does                                            |
|-------------------------|-------------------------------------------------|
| `pwd`, `cd [dir]`       | show / change remote directory                  |
| `ls [path]`             | list with type, size, modified time             |
| `mkdir`, `rmdir <path>` | create / remove a directory                     |
| `touch`, `rm <path>`    | create (or refresh) / delete a file             |
| `mv <src> <dst>`        | rename or move; into `dst` if it is a directory |
| `cat <file>`            | print a file                                    |
| `write <file> <text>`   | replace a file's content with the text          |
| `get <file>`            | download into your current local directory      |
| `put <file>`            | upload a local file into the remote directory   |
| `exit`                  | quit the client                                 |

Ctrl+C never quits the client: at the prompt it redraws the prompt, and during
a `get`/`put` it cancels that transfer. `get` and `put` overwrite existing files.

## Build and test

    make
    tests/run.sh      # needs port 5050 free

Requires Linux (epoll), gcc and pthreads. The client connects to `127.0.0.1`.
