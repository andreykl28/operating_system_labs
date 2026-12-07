#include "transport.h"

#include <array>
#include <charconv>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <system_error>

#include <pthread.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <unistd.h>

namespace {

using namespace lab;

void append_matches(std::string_view text, std::string_view pattern, std::string &output)
{
    if (pattern.size() > text.size()) {
        output.append("-1");
        return;
    }

    std::vector<std::uint32_t> prefix(pattern.size());
    std::size_t matched = 0;
    for (std::size_t i = 1; i < pattern.size(); ++i) {
        while (matched > 0 && pattern[i] != pattern[matched]) {
            matched = prefix[matched - 1];
        }
        matched += pattern[i] == pattern[matched];
        prefix[i] = static_cast<std::uint32_t>(matched);
    }

    const auto start = output.size();
    matched = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        while (matched > 0 && text[i] != pattern[matched]) {
            matched = prefix[matched - 1];
        }
        matched += text[i] == pattern[matched];
        if (matched == pattern.size()) {
            if (output.size() != start) {
                output.push_back(';');
            }
            std::array<char, 24> position{};
            const auto digits = std::to_chars(position.data(),
                                              position.data() + position.size(),
                                              i + 1 - pattern.size());
            output.append(position.data(), digits.ptr);
            matched = prefix[matched - 1];
        }
    }
    if (output.size() == start) {
        output.append("-1");
    }
}

Message compute(const Message &request)
{
    const auto data = request.body();
    const auto text_size = request.header().text_size;
    const auto text = data.substr(0, text_size);
    const auto pattern = data.substr(text_size);
    if (text.size() > max_text_size || pattern.empty()) {
        return Message(request.reply_buffer(Operation::failed) + "Invalid search input");
    }
    try {
        auto output = request.reply_buffer(Operation::result);
        append_matches(text, pattern, output);
        return Message(std::move(output));
    } catch (const std::exception &) {
        return Message(request.reply_buffer(Operation::failed) + "Search failed");
    }
}

class SearchThread {
public:
    SearchThread(const char *id, bool verbose) : id_(id), verbose_(verbose)
    {
        const int error = pthread_create(&thread_, nullptr, entry, this);
        if (error != 0) {
            throw std::system_error(error, std::generic_category(), "pthread_create");
        }
    }

    ~SearchThread()
    {
        {
            std::lock_guard lock(mutex_);
            stopped_ = true;
        }
        ready_.notify_one();
        const int error = pthread_join(thread_, nullptr);
        if (error != 0) {
            std::fprintf(stderr, "node=%s: pthread_join: error %d\n", id_, error);
        }
    }

    void submit(Message message)
    {
        {
            std::lock_guard lock(mutex_);
            requests_.push_back(std::move(message));
        }
        ready_.notify_one();
    }

    std::optional<Message> take_result()
    {
        std::lock_guard lock(mutex_);
        if (failed_) {
            throw std::runtime_error("Search thread failed");
        }
        if (replies_.empty()) {
            return std::nullopt;
        }
        Message result(std::move(replies_.front()));
        replies_.pop_front();
        return result;
    }

private:
    static void *entry(void *arg)
    {
        auto &searcher = *static_cast<SearchThread *>(arg);
        try {
            searcher.run();
        } catch (const std::exception &error) {
            std::fprintf(stderr, "node=%s: %s\n", searcher.id_, error.what());
            std::lock_guard lock(searcher.mutex_);
            searcher.failed_ = true;
        }
        return nullptr;
    }

    void run()
    {
        if (verbose_) {
            std::fprintf(stderr, "node=%s pid=%d search_tid=%d\n", id_, getpid(), gettid());
        }
        std::unique_lock lock(mutex_);
        for (;;) {
            ready_.wait(lock, [this] { return stopped_ || !requests_.empty(); });
            if (stopped_) {
                return;
            }
            Message request(std::move(requests_.front()));
            requests_.pop_front();
            lock.unlock();
            auto reply = compute(request);
            lock.lock();
            replies_.push_back(std::move(reply));
        }
    }

    const char *id_;
    bool verbose_;
    pthread_t thread_{};
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Message> requests_;
    std::deque<Message> replies_;
    bool stopped_ = false;
    bool failed_ = false;
};

class ShutdownSignal {
public:
    ShutdownSignal()
    {
        sigset_t signals;
        sigemptyset(&signals);
        sigaddset(&signals, SIGINT);
        sigaddset(&signals, SIGTERM);
        const int error = pthread_sigmask(SIG_BLOCK, &signals, nullptr);
        if (error != 0) {
            throw std::system_error(error, std::generic_category(), "pthread_sigmask");
        }
        fd_ = signalfd(-1, &signals, SFD_CLOEXEC);
        if (fd_ == -1) {
            throw std::system_error(errno, std::generic_category(), "signalfd");
        }
    }

    ~ShutdownSignal()
    {
        close(fd_);
    }

    int fd() const { return fd_; }

private:
    int fd_;
};

template <typename Number>
Number parse_number(std::string_view value)
{
    Number result{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size()) {
        throw std::invalid_argument("Invalid worker argument");
    }
    return result;
}

void run_worker(const char *directory, Endpoint self, const char *id, bool verbose)
{
    ShutdownSignal shutdown;
    Mailbox mailbox(directory, self);
    SearchThread search(id, verbose);
    if (verbose) {
        std::fprintf(stderr, "node=%s pid=%d io_tid=%d\n", id, getpid(), gettid());
    }
    std::size_t outstanding = 0;
    for (;;) {
        const int events = mailbox.wait(outstanding == 0 ? -1 : 20, shutdown.fd());
        if ((events & Mailbox::input_ready) != 0) {
            return;
        }
        while (auto reply = search.take_result()) {
            if (!mailbox.forward(std::move(*reply)) && verbose) {
                std::fprintf(stderr, "node=%s: invalid reply route\n", id);
            }
            --outstanding;
        }
        auto packet = mailbox.receive();
        if (!packet || !packet->valid()) {
            continue;
        }
        const auto info = packet->header();
        if (packet->endpoint(info.position) != self || info.position == 0) {
            continue;
        }
        if (packet->returning() || info.position + 1 < info.hops) {
            if (!mailbox.forward(std::move(*packet)) && verbose) {
                std::fprintf(stderr, "node=%s: invalid forwarding route\n", id);
            }
        } else if (info.operation == Operation::ping) {
            if (!mailbox.forward(Message(packet->reply_buffer(Operation::pong))) && verbose) {
                std::fprintf(stderr, "node=%s: invalid ping reply route\n", id);
            }
        } else if (info.operation == Operation::search) {
            search.submit(std::move(*packet));
            ++outstanding;
        }
    }
}

} // namespace

int main(int argc, char **argv)
{
    if (argc != 5 && (argc != 6 || std::string_view(argv[5]) != "--verbose")) {
        std::fprintf(stderr, "worker is started by controller\n");
        return 2;
    }
    try {
        const auto endpoint = parse_number<lab::Endpoint>(argv[2]);
        const auto controller = parse_number<pid_t>(argv[3]);
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) == -1) {
            throw std::system_error(errno, std::generic_category(), "prctl");
        }
        if (getppid() == controller && controller > 0 && endpoint != lab::controller_endpoint) {
            run_worker(argv[1], endpoint, argv[4], argc == 6);
            return 0;
        }
        std::fprintf(stderr, "worker has no controller\n");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "node=%s: %s\n", argv[4], error.what());
    }
    return 1;
}
