#include "transport.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <unordered_set>
#include <utility>

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace {

using namespace lab;
using namespace std::chrono_literals;

constexpr int root_id = -1;
constexpr auto probe_timeout = 2s;
constexpr auto probe_interval = 1s;
constexpr auto shutdown_timeout = 500ms;

static_assert(std::atomic_bool::is_always_lock_free);
std::atomic_bool interrupted{false};

void request_shutdown(int)
{
    interrupted.store(true, std::memory_order_relaxed);
}

void setup_signals()
{
    struct sigaction action{};
    action.sa_handler = request_shutdown;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, nullptr) == -1 || sigaction(SIGTERM, &action, nullptr) == -1) {
        throw std::system_error(errno, std::generic_category(), "sigaction");
    }
    action.sa_handler = SIG_DFL;
    if (sigaction(SIGCHLD, &action, nullptr) == -1) {
        throw std::system_error(errno, std::generic_category(), "sigaction SIGCHLD");
    }
    action.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &action, nullptr) == -1) {
        throw std::system_error(errno, std::generic_category(), "sigaction SIGPIPE");
    }
}

class SessionDirectory {
public:
    SessionDirectory() : path_("/tmp/os-labs-678.XXXXXX")
    {
        if (mkdtemp(path_.data()) == nullptr) {
            throw std::system_error(errno, std::generic_category(), "mkdtemp");
        }
    }

    ~SessionDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
        if (error) {
            std::fprintf(stderr, "%s: %s\n", path_.c_str(), error.message().c_str());
        }
    }

    const std::string &path() const { return path_; }

private:
    std::string path_;
};

class LineInput {
public:
    void read_chunk()
    {
        const auto count = read(STDIN_FILENO, bytes_.data(), bytes_.size());
        if (count < 0) {
            if (errno != EINTR) {
                throw std::system_error(errno, std::generic_category(), "read stdin");
            }
            return;
        }
        eof_ = count == 0;
        cursor_ = 0;
        end_ = static_cast<std::size_t>(count);
    }

    std::optional<std::string> take_line(std::size_t limit)
    {
        const char *begin = bytes_.data() + cursor_;
        const char *end = bytes_.data() + end_;
        const char *newline = std::find(begin, end, '\n');
        const auto count = static_cast<std::size_t>(newline - begin);
        const auto append = std::min(count, limit - line_.size());
        line_.append(begin, append);
        truncated_ |= append < count;
        cursor_ += count;
        if (newline != end) {
            ++cursor_;
        } else if (!eof_ || line_.empty()) {
            return std::nullopt;
        }
        if (!truncated_ && !line_.empty() && line_.back() == '\r') {
            line_.pop_back();
        }
        truncated_ = false;
        return std::exchange(line_, {});
    }

    bool eof() const { return eof_; }

private:
    std::array<char, 64 * 1024> bytes_{};
    std::size_t cursor_ = 0;
    std::size_t end_ = 0;
    bool eof_ = false;
    bool truncated_ = false;
    std::string line_;
};

void output(std::string_view result)
{
    std::cout << result << std::endl;
}

void exec_error(int id, std::string_view message)
{
    std::cout << "Error:" << id << ": " << message << std::endl;
}

void signal_child(pid_t pid, int signal)
{
    if (kill(pid, signal) == -1 && errno != ESRCH) {
        std::perror("kill worker");
    }
}

void wait_child(pid_t pid)
{
    pid_t result;
    do {
        result = waitpid(pid, nullptr, 0);
    } while (result == -1 && errno == EINTR);
    if (result == -1 && errno != ECHILD) {
        std::perror("waitpid worker");
    }
}

struct Node {
    int parent;
    Endpoint endpoint;
    pid_t pid = 0;
};

struct PendingSearch {
    int id;
    Route route;
    Clock::time_point check_at;
    bool waiting_for_probe = false;
};

class Controller {
public:
    explicit Controller(bool verbose)
        : mailbox_(directory_.path(), controller_endpoint),
          worker_path_(std::filesystem::canonical("/proc/self/exe").parent_path() / "worker"),
          verbose_(verbose)
    {
        if (verbose_) {
            std::fprintf(stderr, "controller pid=%d tid=%d\n", getpid(), gettid());
        }
    }

    ~Controller()
    {
        signal_all(SIGKILL);
        for (const auto &[id, node] : nodes_) {
            if (node.pid > 0) {
                wait_child(node.pid);
            }
        }
    }

    void create(int id, int parent)
    {
        if (id == root_id) {
            output("Error: ID -1 is reserved");
            return;
        }
        if (nodes_.count(id) != 0) {
            output("Error: Already exists");
            return;
        }
        if (parent != root_id && nodes_.count(parent) == 0) {
            output("Error: Parent not found");
            return;
        }
        auto route = route_to(parent);
        if (parent != root_id && !probe(route)) {
            output("Error: Parent is unavailable");
            return;
        }

        auto it = nodes_.emplace(id, Node{parent, next_endpoint_++}).first;
        Node &node = it->second;
        const int error = spawn(id, node);
        if (error != 0) {
            nodes_.erase(it);
            output("Error: " + std::error_code(error, std::generic_category()).message());
            return;
        }
        live_.insert(node.endpoint);
        route.push_back(node.endpoint);
        if (!probe(route)) {
            terminate(node);
            nodes_.erase(it);
            const bool parent_available = parent == root_id || probe(route_to(parent));
            output(parent_available ? "Error: Worker did not start" : "Error: Parent is unavailable");
            return;
        }
        output("Ok: " + std::to_string(node.pid));
    }

    void ping(int id)
    {
        if (nodes_.count(id) == 0) {
            output("Error: Not found");
            return;
        }
        output(probe(route_to(id)) ? "Ok: 1" : "Ok: 0");
    }

    void search(int id, std::string_view text, std::string_view pattern)
    {
        if (nodes_.count(id) == 0) {
            exec_error(id, "Not found");
            return;
        }
        auto route = route_to(id);
        if (!route_live(route)) {
            exec_error(id, "Node is unavailable");
            return;
        }
        if (text.size() > max_text_size || pattern.empty() || !alphanumeric(text)) {
            exec_error(id, "Invalid search input");
            return;
        }
        const Request request = next_request_++;
        if (!mailbox_.forward(Message::request(request, Operation::search, route, text, pattern))) {
            exec_error(id, "Invalid route");
            return;
        }
        searches_.emplace(request, PendingSearch{id, std::move(route),
                                                 Clock::now() + probe_interval});
    }

    void remove(int id)
    {
        const auto it = nodes_.find(id);
        if (it == nodes_.end()) {
            output("Error: Not found");
            return;
        }
        if (!probe(route_to(id))) {
            output("Error: Node is unavailable");
            return;
        }
        const auto endpoint = it->second.endpoint;
        // Let searches with the old route return before changing the topology.
        while (!interrupted && it->second.pid > 0 && has_search_through(endpoint)) {
            service(50);
        }
        if (interrupted || it->second.pid == 0) {
            output("Error: Node is unavailable");
            return;
        }
        terminate(it->second);
        for (auto &[child_id, child] : nodes_) {
            if (child.parent == id) {
                child.parent = it->second.parent;
            }
        }
        nodes_.erase(it);
        output("Ok");
    }

    int service(long milliseconds, int fd = -1)
    {
        const int events = mailbox_.wait(milliseconds, fd);
        // Limit each pass so incoming replies cannot starve the input or timeouts.
        for (int count = 0; count < 32; ++count) {
            auto message = mailbox_.receive();
            if (!message) {
                break;
            }
            handle_reply(*message);
        }
        reap();
        check_searches();
        return events;
    }

    void finish()
    {
        while (!interrupted && !searches_.empty()) {
            service(50);
        }
        searches_.clear();
        signal_all(SIGTERM);
        const auto deadline = Clock::now() + shutdown_timeout;
        while (!live_.empty() && Clock::now() < deadline) {
            service(20);
        }
    }

private:
    int spawn(int id, Node &node)
    {
        auto worker = worker_path_.string();
        auto directory = directory_.path();
        auto endpoint = std::to_string(node.endpoint);
        auto controller_pid = std::to_string(getpid());
        auto node_id = std::to_string(id);
        char verbose[] = "--verbose";
        char *args[] = {worker.data(), directory.data(), endpoint.data(), controller_pid.data(),
                        node_id.data(), verbose_ ? verbose : nullptr, nullptr};
        return posix_spawn(&node.pid, args[0], nullptr, nullptr, args, environ);
    }

    Route route_to(int id) const
    {
        Route route;
        while (id != root_id) {
            const auto &node = nodes_.at(id);
            route.push_back(node.endpoint);
            id = node.parent;
        }
        route.push_back(controller_endpoint);
        std::reverse(route.begin(), route.end());
        return route;
    }

    bool route_live(const Route &route) const
    {
        return std::all_of(route.begin() + 1, route.end(), [this](Endpoint endpoint) {
            return live_.count(endpoint) != 0;
        });
    }

    bool probe(const Route &route)
    {
        if (!route_live(route)) {
            return false;
        }
        probe_id_ = next_request_++;
        probe_reply_ = false;
        if (!mailbox_.forward(Message::request(probe_id_, Operation::ping, route))) {
            probe_id_ = 0;
            return false;
        }
        const auto deadline = Clock::now() + probe_timeout;
        while (!interrupted && !probe_reply_ && route_live(route) && Clock::now() < deadline) {
            service(25);
        }
        probe_id_ = 0;
        return probe_reply_ && route_live(route);
    }

    void handle_reply(const Message &message)
    {
        if (!message.valid() || !message.returning()) {
            return;
        }
        const auto info = message.header();
        if (info.position != 0) {
            return;
        }
        if (info.request == probe_id_ && info.operation == Operation::pong) {
            probe_reply_ = true;
            return;
        }
        auto it = searches_.find(info.request);
        if (it == searches_.end()) {
            return;
        }
        switch (info.operation) {
        case Operation::result:
            std::cout << "Ok:" << it->second.id << ": " << message.body() << std::endl;
            searches_.erase(it);
            break;
        case Operation::failed:
            exec_error(it->second.id, message.body());
            searches_.erase(it);
            break;
        case Operation::pong:
            it->second.waiting_for_probe = false;
            it->second.check_at = Clock::now() + probe_interval;
            break;
        default:
            break;
        }
    }

    void check_searches()
    {
        const auto now = Clock::now();
        for (auto it = searches_.begin(); it != searches_.end();) {
            auto &[request, search] = *it;
            const bool expired = now >= search.check_at;
            if (!route_live(search.route) || (expired && search.waiting_for_probe)) {
                exec_error(search.id, "Node is unavailable");
                it = searches_.erase(it);
                continue;
            }
            if (expired) {
                // A long search may continue as long as its route still answers small probes.
                if (!mailbox_.forward(Message::request(request, Operation::ping, search.route))) {
                    exec_error(search.id, "Invalid route");
                    it = searches_.erase(it);
                    continue;
                }
                search.waiting_for_probe = true;
                search.check_at = now + probe_timeout;
            }
            ++it;
        }
    }

    bool has_search_through(Endpoint endpoint) const
    {
        return std::any_of(searches_.begin(), searches_.end(), [endpoint](const auto &entry) {
            const auto &route = entry.second.route;
            return std::find(route.begin(), route.end(), endpoint) != route.end();
        });
    }

    void reap()
    {
        for (;;) {
            const pid_t pid = waitpid(-1, nullptr, WNOHANG);
            if (pid == 0 || (pid == -1 && errno == ECHILD)) {
                return;
            }
            if (pid == -1) {
                if (errno == EINTR) {
                    continue;
                }
                throw std::system_error(errno, std::generic_category(), "waitpid");
            }
            for (auto &[id, node] : nodes_) {
                if (node.pid == pid) {
                    live_.erase(node.endpoint);
                    node.pid = 0;
                    break;
                }
            }
        }
    }

    void signal_all(int signal)
    {
        for (const auto &[id, node] : nodes_) {
            if (node.pid > 0) {
                signal_child(node.pid, signal);
            }
        }
    }

    void terminate(Node &node)
    {
        if (node.pid == 0) {
            return;
        }
        signal_child(node.pid, SIGTERM);
        const auto deadline = Clock::now() + shutdown_timeout;
        while (node.pid > 0 && Clock::now() < deadline) {
            service(20);
        }
        if (node.pid > 0) {
            signal_child(node.pid, SIGKILL);
            wait_child(node.pid);
            live_.erase(node.endpoint);
            node.pid = 0;
        }
    }

    SessionDirectory directory_;
    Mailbox mailbox_;
    std::filesystem::path worker_path_;
    bool verbose_;
    std::map<int, Node> nodes_;
    std::unordered_set<Endpoint> live_;
    std::map<Request, PendingSearch> searches_;
    Endpoint next_endpoint_ = 1;
    Request next_request_ = 1;
    Request probe_id_ = 0;
    bool probe_reply_ = false;
};

std::optional<std::string> next_line(Controller &controller, LineInput &input,
                                    std::size_t limit = std::numeric_limits<std::size_t>::max())
{
    while (!interrupted) {
        if (auto line = input.take_line(limit)) {
            return line;
        }
        if (input.eof()) {
            break;
        }
        if (controller.service(50, STDIN_FILENO) & (Mailbox::input_ready | Mailbox::input_closed)) {
            input.read_chunk();
        }
    }
    return std::nullopt;
}

bool take_id(std::istream &input, int &result)
{
    std::string token;
    if (!(input >> token)) {
        return false;
    }
    std::string_view id(token);
    if (id.front() == '+' && id.size() > 1 && id[1] >= '0' && id[1] <= '9') {
        id.remove_prefix(1);
    }
    const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), result);
    return error == std::errc{} && end == id.data() + id.size();
}

bool at_end(std::istream &input)
{
    return (input >> std::ws).eof();
}

void run(Controller &controller)
{
    LineInput input;
    while (auto line = next_line(controller, input)) {
        controller.service(0);
        std::istringstream command(*line);
        std::string name;
        if (!(command >> name)) {
            continue;
        }
        if (name != "create" && name != "remove" && name != "ping" && name != "exec") {
            output("Error: Unknown command");
            continue;
        }
        int id = 0;
        if (!take_id(command, id)) {
            output("Error: Invalid ID");
            continue;
        }
        if (name == "create") {
            int parent = root_id;
            if (at_end(command) || (take_id(command, parent) && at_end(command))) {
                controller.create(id, parent);
            } else {
                output("Error: Expected create id [parent]");
            }
        } else if (!at_end(command)) {
            output("Error: Extra arguments");
        } else if (name == "ping") {
            controller.ping(id);
        } else if (name == "remove") {
            controller.remove(id);
        } else {
            auto text = next_line(controller, input, max_text_size + 1);
            // Once the pattern is longer than the text, its remaining bytes cannot affect the result.
            auto pattern = next_line(controller, input, text ? text->size() + 2 : 2);
            if (text && pattern) {
                controller.search(id, *text, *pattern);
            } else if (!interrupted) {
                exec_error(id, "Expected text and pattern");
            }
        }
    }
    controller.finish();
}

} // namespace

int main(int argc, char **argv)
{
    const bool verbose = argc == 2 && std::string_view(argv[1]) == "--verbose";
    if (argc != 1 && !verbose) {
        std::fprintf(stderr, "Usage: %s [--verbose]\n", argv[0]);
        return 2;
    }
    try {
        setup_signals();
        std::cout.exceptions(std::ios::badbit | std::ios::failbit);
        Controller controller(verbose);
        run(controller);
        return interrupted ? 130 : 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "controller: %s\n", error.what());
        return 1;
    }
}
