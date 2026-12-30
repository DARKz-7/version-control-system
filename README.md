# Version Control System in C++

`minivcs` is a small Git-style version control system written in **C++17**.

## Commands

| Command | What it does |
|---|---|
| `minivcs init` | Creates a repository in `.minivcs/` |
| `minivcs add <path>...` | Stages files or directories, including deletions |
| `minivcs commit -m "msg"` | Saves a snapshot under an 8-character hash |
| `minivcs log` | Shows history, newest first |
| `minivcs revert <hash> [--force]` | Restores a snapshot and records it as a new commit |

Run commands from the repository's root folder.

## Build and try

```bash
g++ -std=c++17 -O2 -Wall -Wextra -o minivcs minivcs.cpp
./minivcs init                 # Windows: .\minivcs.exe
echo hello > notes.txt
./minivcs add notes.txt
./minivcs commit -m "first"
./minivcs log
```

## Design

- **History:** a custom singly linked list with a tail pointer, so appending is O(1). Lookup by hash is O(n).
- **Staging:** `.minivcs/index/` holds a copy of every tracked file.
- **Snapshots:** each commit recursively copies the index to `.minivcs/commits/<hash>/`.
- **Hashing:** FNV-1a over file names and contents, read in 64 KB blocks, folded to 8 hex characters.
- **Safety:** `revert` refuses to overwrite uncommitted or untracked work unless `--force` is given.

## Benchmark

`python benchmark.py` (after building) runs 120 add + commit cycles with an 11 MB file tracked. On a single-core Linux sandbox:

| Command | Average | Max |
|---|---|---|
| add | 0.005 s | 0.054 s |
| commit | 0.046 s | 0.058 s |
| revert (one run) | 0.126 s | 0.126 s |

Timings vary with hardware and file system.

## Limitations

- Each commit stores a full copy, so disk use grows with every commit. The benchmark needs over 1 GB of temporary space.
- FNV-1a is not cryptographic.
- No branches, merges or diffs.
- A commit interrupted halfway is not fully atomic.
