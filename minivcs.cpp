// minivcs: a small Git-style version control system (C++17).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using std::string;

const fs::path REPO = ".minivcs";
const fs::path INDEX = REPO / "index";      // staging area
const fs::path COMMITS = REPO / "commits";  // one snapshot per commit
const fs::path LOG = REPO / "log";          // commit history, oldest first

// ---------- File helpers ----------

// All files under root, as sorted relative paths. Skips .minivcs and symlinks.
std::set<string> listFiles(const fs::path& root) {
    std::set<string> files;
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
        if (it->path().filename() == REPO) {
            it.disable_recursion_pending();
        } else if (!it->is_symlink() && it->is_regular_file()) {
            files.insert(it->path().lexically_relative(root).generic_string());
        }
    }
    return files;
}

void copyFile(const fs::path& from, const fs::path& to) {
    if (to.has_parent_path()) fs::create_directories(to.parent_path());
    fs::copy_file(from, to, fs::copy_options::overwrite_existing);
}

// Recursively copies a directory tree.
void copyTree(const fs::path& from, const fs::path& to) {
    fs::create_directories(to);
    for (const auto& entry : fs::directory_iterator(from)) {
        fs::path target = to / entry.path().filename();
        if (entry.is_directory()) copyTree(entry.path(), target);
        else copyFile(entry.path(), target);
    }
}

// FNV-1a, a fast non-cryptographic hash.
uint64_t fnv1a(const char* data, size_t n, uint64_t h = 14695981039346656037ULL) {
    for (size_t i = 0; i < n; ++i) {
        h ^= static_cast<unsigned char>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

// Hash of a file's bytes, read in 64 KB blocks.
uint64_t hashFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.generic_string());
    std::vector<char> buffer(1 << 16);
    uint64_t h = fnv1a(nullptr, 0);
    while (in) {
        in.read(buffer.data(), buffer.size());
        h = fnv1a(buffer.data(), static_cast<size_t>(in.gcount()), h);
    }
    return h;
}

string hex8(uint64_t h) {
    char out[9];
    std::snprintf(out, sizeof out, "%08x", static_cast<unsigned>((h >> 32) ^ (h & 0xffffffffULL)));
    return out;
}

// One hash describing every file name and content in a tree.
string hashTree(const fs::path& root) {
    string summary;
    for (const auto& f : listFiles(root))
        summary += f + '\0' + std::to_string(hashFile(root / f)) + '\n';
    return hex8(fnv1a(summary.data(), summary.size()));
}

bool sameFile(const fs::path& a, const fs::path& b) {
    return fs::is_regular_file(a) && fs::is_regular_file(b) &&
           fs::file_size(a) == fs::file_size(b) && hashFile(a) == hashFile(b);
}

// ---------- Commit history: singly linked list ----------

class Commit {
public:
    string hash, tree, time, message;

    // New commit: the timestamp is taken now.
    Commit(string h, string t, string msg) : hash(std::move(h)), tree(std::move(t)), message(std::move(msg)) {
        std::time_t now = std::time(nullptr);
        char buf[20];
        std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", std::localtime(&now));
        time = buf;
    }

    // Commit loaded from the log: the timestamp is already known.
    Commit(string h, string t, string when, string msg)
        : hash(std::move(h)), tree(std::move(t)), time(std::move(when)), message(std::move(msg)) {}
};

class History {
    struct Node {
        Commit commit;
        std::unique_ptr<Node> next;
        explicit Node(Commit c) : commit(std::move(c)) {}
    };
    std::unique_ptr<Node> head;
    Node* tail = nullptr;  // makes append O(1)
    size_t count = 0;

public:
    History() = default;

    // Frees nodes in a loop, so a long history cannot overflow the stack.
    ~History() {
        while (head) head = std::move(head->next);
    }

    void append(Commit c) {
        auto node = std::make_unique<Node>(std::move(c));
        Node* raw = node.get();
        if (tail) tail->next = std::move(node);
        else head = std::move(node);
        tail = raw;
        ++count;
    }

    const Commit* find(const string& hash) const {
        for (Node* n = head.get(); n; n = n->next.get())
            if (n->commit.hash == hash) return &n->commit;
        return nullptr;
    }

    const Commit* latest() const { return tail ? &tail->commit : nullptr; }
    size_t size() const { return count; }

    std::vector<const Commit*> newestFirst() const {
        std::vector<const Commit*> out;
        for (Node* n = head.get(); n; n = n->next.get()) out.push_back(&n->commit);
        std::reverse(out.begin(), out.end());
        return out;
    }
};

// ---------- Repository ----------

class Repository {
    History history;

    void load() {
        std::ifstream in(LOG);
        string line;
        while (std::getline(in, line)) {
            std::istringstream row(line);
            string hash, tree, time, message;
            if (std::getline(row, hash, '|') && std::getline(row, tree, '|') && std::getline(row, time, '|')) {
                std::getline(row, message);
                history.append(Commit(hash, tree, time, message));
            }
        }
    }

    // Snapshots the index, then records it in the log.
    void record(string message) {
        std::replace(message.begin(), message.end(), '\n', ' ');
        string tree = hashTree(INDEX);
        string seed = tree + message + std::to_string(std::time(nullptr)) + std::to_string(history.size());
        string hash = hex8(fnv1a(seed.data(), seed.size()));
        while (history.find(hash)) {  // resolve a collision
            seed += '+';
            hash = hex8(fnv1a(seed.data(), seed.size()));
        }
        fs::remove_all(COMMITS / hash);  // leftover from an interrupted commit
        copyTree(INDEX, COMMITS / hash);
        Commit c(hash, tree, message);
        std::ofstream out(LOG, std::ios::app);
        out << c.hash << '|' << c.tree << '|' << c.time << '|' << c.message << '\n';
        out.close();
        if (!out) throw std::runtime_error("cannot write the log");
        history.append(std::move(c));
        std::cout << "[" << hash << "] " << message << '\n';
    }

    // True if something is staged or modified but not committed.
    bool isDirty() const {
        const Commit* last = history.latest();
        if (last ? hashTree(INDEX) != last->tree : !listFiles(INDEX).empty()) return true;
        for (const auto& f : listFiles(INDEX))
            if (!sameFile(f, INDEX / f)) return true;
        return false;
    }

public:
    static void init() {
        if (fs::exists(REPO)) throw std::runtime_error("repository already exists");
        fs::create_directories(INDEX);
        fs::create_directories(COMMITS);
        std::ofstream log(LOG);
        std::cout << "Initialized empty repository in " << REPO.string() << '\n';
    }

    Repository() {
        if (!fs::is_directory(REPO)) throw std::runtime_error("not a repository (run: minivcs init)");
        load();
    }

    // Stages a file or directory. A missing but tracked path is staged as deleted.
    void add(const string& arg) {
        fs::path p = fs::path(arg).lexically_normal();
        if (!p.has_filename()) p = p.parent_path();  // trailing slash
        if (p.empty()) p = ".";
        if (p.is_absolute() || *p.begin() == ".." || *p.begin() == REPO)
            throw std::runtime_error("path must be inside the repository: " + arg);

        if (fs::is_regular_file(p)) {
            if (fs::is_directory(INDEX / p)) fs::remove_all(INDEX / p);
            copyFile(p, INDEX / p);
        } else if (fs::is_directory(p)) {
            string prefix = p == "." ? "" : p.generic_string() + "/";
            for (const auto& f : listFiles(INDEX))
                if (f.rfind(prefix, 0) == 0 && !fs::is_regular_file(f)) fs::remove(INDEX / f);
            for (const auto& f : listFiles("."))
                if (f.rfind(prefix, 0) == 0) copyFile(f, INDEX / f);
        } else if (p != "." && fs::exists(INDEX / p)) {
            fs::remove_all(INDEX / p);
        } else {
            throw std::runtime_error("no such file: " + arg);
        }
        std::cout << "Staged " << arg << '\n';
    }

    void commit(const string& message) {
        const Commit* last = history.latest();
        bool unchanged = last ? hashTree(INDEX) == last->tree : listFiles(INDEX).empty();
        if (unchanged) throw std::runtime_error("nothing to commit");
        record(message);
    }

    void log() const {
        if (!history.size()) std::cout << "No commits yet.\n";
        for (const Commit* c : history.newestFirst())
            std::cout << "commit " << c->hash << "\nDate:  " << c->time << "\n    " << c->message << "\n\n";
    }

    // Restores a snapshot and records the rollback as a new commit.
    void revert(const string& hash, bool force) {
        const Commit* target = history.find(hash);
        if (!target) throw std::runtime_error("unknown commit: " + hash);
        const fs::path snapshot = COMMITS / target->hash;
        if (!fs::is_directory(snapshot)) throw std::runtime_error("snapshot is missing");

        const auto wanted = listFiles(snapshot);
        const auto tracked = listFiles(INDEX);
        if (!force) {
            if (isDirty()) throw std::runtime_error("uncommitted changes (commit them or use --force)");
            for (const auto& f : wanted)
                if (!tracked.count(f) && fs::exists(f) && !sameFile(f, snapshot / f))
                    throw std::runtime_error("untracked file would be overwritten: " + f);
        }

        for (const auto& f : tracked) {
            if (wanted.count(f)) continue;
            fs::remove(f);
            // Remove directories that are now empty.
            for (fs::path d = fs::path(f).parent_path(); !d.empty() && fs::is_directory(d) && fs::is_empty(d); d = d.parent_path())
                fs::remove(d);
        }
        for (const auto& f : wanted) copyFile(snapshot / f, f);
        fs::remove_all(INDEX);
        copyTree(snapshot, INDEX);

        if (hashTree(INDEX) == history.latest()->tree) std::cout << "Restored " << hash << '\n';
        else record("Revert to " + hash);
    }
};

int main(int argc, char** argv) {
    const std::vector<string> args(argv + 1, argv + argc);
    const string cmd = args.empty() ? "" : args[0];
    try {
        if (cmd == "init" && args.size() == 1) {
            Repository::init();
        } else if (cmd == "add" && args.size() >= 2) {
            Repository repo;
            for (size_t i = 1; i < args.size(); ++i) repo.add(args[i]);
        } else if (cmd == "commit" && args.size() == 3 && args[1] == "-m" && !args[2].empty()) {
            Repository().commit(args[2]);
        } else if (cmd == "log" && args.size() == 1) {
            Repository().log();
        } else if (cmd == "revert" && (args.size() == 2 || (args.size() == 3 && args[2] == "--force"))) {
            Repository().revert(args[1], args.size() == 3);
        } else {
            std::cout << "usage:\n  minivcs init\n  minivcs add <path>...\n  minivcs commit -m \"message\"\n"
                         "  minivcs log\n  minivcs revert <hash> [--force]\n";
            return 1;
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
