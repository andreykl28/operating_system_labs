#ifndef LAB678_TRANSPORT_H
#define LAB678_TRANSPORT_H

#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <zmq.h>

namespace lab {

using Endpoint = std::uint64_t;
using Request = std::uint64_t;
using Route = std::vector<Endpoint>;
using Clock = std::chrono::steady_clock;

inline constexpr Endpoint controller_endpoint = 0;
inline constexpr std::size_t max_text_size = 100'000'000;

enum class Operation : std::uint32_t { ping, search, pong, result, failed };

// Every peer runs the same native binary protocol on this Linux host.
struct Header {
    Request request;
    std::uint64_t text_size;
    std::uint32_t hops;
    std::uint32_t position;
    Operation operation;
    std::uint32_t reserved;
};

class Message {
public:
    Message();
    explicit Message(std::string bytes);
    Message(Message &&other) noexcept;
    Message &operator=(Message &&other) = delete;
    ~Message();

    static Message request(Request id, Operation operation, const Route &route,
                           std::string_view text = {}, std::string_view pattern = {});

    bool valid() const;
    Header header() const;
    Endpoint endpoint(std::uint32_t position) const;
    std::string_view body() const;
    std::string reply_buffer(Operation operation) const;
    bool returning() const;
    std::optional<Endpoint> advance();

private:
    const char *data() const;
    std::size_t prefix_size() const;

    mutable zmq_msg_t frame_;
    friend class Mailbox;
};

class Mailbox {
public:
    static constexpr int input_ready = ZMQ_POLLIN;
    static constexpr int input_closed = ZMQ_POLLERR;

    Mailbox(std::string directory, Endpoint self);
    // Both the mailbox and an optional native file descriptor can wake the event loop.
    int wait(long milliseconds, int fd = -1);
    std::optional<Message> receive();
    bool forward(Message message);

private:
    struct ContextCloser { void operator()(void *context) const noexcept; };
    struct SocketCloser { void operator()(void *socket) const noexcept; };
    using Socket = std::unique_ptr<void, SocketCloser>;

    struct Outbox {
        Socket socket;
        std::deque<Message> pending;
        Clock::time_point last_used;
    };

    std::string address(Endpoint endpoint) const;
    Socket make_socket(int type) const;
    Outbox &outbox(Endpoint endpoint);
    static void flush(Outbox &outbox);

    std::string directory_;
    std::unique_ptr<void, ContextCloser> context_;
    Socket inbox_;
    std::unordered_map<Endpoint, Outbox> outboxes_;
    Clock::time_point collect_at_ = Clock::now();
    bool pending_output_ = false;
};

bool alphanumeric(std::string_view text);

} // namespace lab

#endif
