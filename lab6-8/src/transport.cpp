#include "transport.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace lab {
namespace {

std::runtime_error zmq_error(const char *action)
{
    return std::runtime_error(std::string(action) + ": " + zmq_strerror(zmq_errno()));
}

void free_string(void *, void *hint)
{
    delete static_cast<std::string *>(hint);
}

void set_header(std::string &bytes, const Header &header)
{
    std::memcpy(bytes.data(), &header, sizeof(header));
}

} // namespace

Message::Message()
{
    if (zmq_msg_init(&frame_) == -1) {
        throw zmq_error("zmq_msg_init");
    }
}

Message::Message(std::string bytes)
{
    auto storage = std::make_unique<std::string>(std::move(bytes));
    if (zmq_msg_init_data(&frame_, storage->data(), storage->size(), free_string,
                          storage.get()) == -1) {
        throw zmq_error("zmq_msg_init_data");
    }
    storage.release();
}

Message::Message(Message &&other) noexcept
{
    // Both operations are infallible for valid zmq_msg_t objects.
    zmq_msg_init(&frame_);
    zmq_msg_move(&frame_, &other.frame_);
}

Message::~Message()
{
    zmq_msg_close(&frame_);
}

Message Message::request(Request id, Operation operation, const Route &route,
                         std::string_view text, std::string_view pattern)
{
    if (route.size() < 2 || route.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument("Invalid route");
    }
    const Header header{id, text.size(), static_cast<std::uint32_t>(route.size()), 0,
                        operation, 0};
    std::string bytes(sizeof(header) + route.size() * sizeof(Endpoint), '\0');
    set_header(bytes, header);
    std::memcpy(bytes.data() + sizeof(header), route.data(), route.size() * sizeof(Endpoint));
    bytes.reserve(bytes.size() + text.size() + pattern.size());
    bytes.append(text);
    bytes.append(pattern);
    return Message(std::move(bytes));
}

const char *Message::data() const
{
    return static_cast<const char *>(zmq_msg_data(&frame_));
}

Header Message::header() const
{
    Header result{};
    std::memcpy(&result, data(), sizeof(result));
    return result;
}

std::size_t Message::prefix_size() const
{
    return sizeof(Header) + header().hops * sizeof(Endpoint);
}

bool Message::valid() const
{
    const auto size = zmq_msg_size(&frame_);
    if (size < sizeof(Header)) {
        return false;
    }
    const auto info = header();
    return info.hops >= 2 && info.hops <= (size - sizeof(Header)) / sizeof(Endpoint)
        && info.position < info.hops && info.operation <= Operation::failed
        && info.text_size <= size - prefix_size() && endpoint(0) == controller_endpoint;
}

Endpoint Message::endpoint(std::uint32_t position) const
{
    Endpoint result{};
    std::memcpy(&result, data() + sizeof(Header) + position * sizeof(result), sizeof(result));
    return result;
}

std::string_view Message::body() const
{
    const auto offset = prefix_size();
    return {data() + offset, zmq_msg_size(&frame_) - offset};
}

std::string Message::reply_buffer(Operation operation) const
{
    auto info = header();
    info.operation = operation;
    info.text_size = 0;
    std::string reply(data(), prefix_size());
    set_header(reply, info);
    return reply;
}

bool Message::returning() const
{
    return header().operation >= Operation::pong;
}

std::optional<Endpoint> Message::advance()
{
    auto info = header();
    if (returning()) {
        if (info.position == 0) {
            return std::nullopt;
        }
        --info.position;
    } else {
        if (info.position + 1 == info.hops) {
            return std::nullopt;
        }
        ++info.position;
    }
    std::memcpy(zmq_msg_data(&frame_), &info, sizeof(info));
    return endpoint(info.position);
}

void Mailbox::ContextCloser::operator()(void *context) const noexcept
{
    while (zmq_ctx_term(context) == -1 && zmq_errno() == EINTR) {
    }
}

void Mailbox::SocketCloser::operator()(void *socket) const noexcept
{
    zmq_close(socket);
}

Mailbox::Mailbox(std::string directory, Endpoint self)
    : directory_(std::move(directory)), context_(zmq_ctx_new())
{
    if (!context_) {
        throw zmq_error("zmq_ctx_new");
    }
    inbox_ = make_socket(ZMQ_PULL);
    if (zmq_bind(inbox_.get(), address(self).c_str()) == -1) {
        throw zmq_error("zmq_bind");
    }
}

std::string Mailbox::address(Endpoint endpoint) const
{
    return "ipc://" + directory_ + '/' + std::to_string(endpoint);
}

Mailbox::Socket Mailbox::make_socket(int type) const
{
    Socket socket(zmq_socket(context_.get(), type));
    if (!socket) {
        throw zmq_error("zmq_socket");
    }
    const int linger = 0;
    if (zmq_setsockopt(socket.get(), ZMQ_LINGER, &linger, sizeof(linger)) == -1) {
        throw zmq_error("ZMQ_LINGER");
    }
    return socket;
}

Mailbox::Outbox &Mailbox::outbox(Endpoint endpoint)
{
    const auto now = Clock::now();
    if (now >= collect_at_) {
        for (auto it = outboxes_.begin(); it != outboxes_.end();) {
            if (now - it->second.last_used > std::chrono::seconds(30)) {
                it = outboxes_.erase(it);
            } else {
                ++it;
            }
        }
        collect_at_ = now + std::chrono::seconds(5);
    }
    auto it = outboxes_.find(endpoint);
    if (it == outboxes_.end()) {
        auto socket = make_socket(ZMQ_PUSH);
        if (zmq_connect(socket.get(), address(endpoint).c_str()) == -1) {
            throw zmq_error("zmq_connect");
        }
        it = outboxes_.emplace(endpoint, Outbox{std::move(socket), {}, now}).first;
    }
    it->second.last_used = now;
    return it->second;
}

void Mailbox::flush(Outbox &outbox)
{
    while (!outbox.pending.empty()) {
        auto &message = outbox.pending.front();
        if (zmq_msg_send(&message.frame_, outbox.socket.get(), ZMQ_DONTWAIT) != -1) {
            outbox.pending.pop_front();
        } else if (zmq_errno() == EAGAIN) {
            return;
        } else if (zmq_errno() != EINTR) {
            throw zmq_error("zmq_msg_send");
        }
    }
}

int Mailbox::wait(long milliseconds, int fd)
{
    if (pending_output_) {
        pending_output_ = false;
        for (auto &[endpoint, channel] : outboxes_) {
            flush(channel);
            pending_output_ |= !channel.pending.empty();
        }
        if (pending_output_ && (milliseconds < 0 || milliseconds > 20)) {
            milliseconds = 20;
        }
    }
    zmq_pollitem_t items[] = {{inbox_.get(), 0, ZMQ_POLLIN, 0}, {nullptr, fd, ZMQ_POLLIN, 0}};
    if (zmq_poll(items, fd < 0 ? 1 : 2, milliseconds) == -1 && zmq_errno() != EINTR) {
        throw zmq_error("zmq_poll");
    }
    return items[1].revents;
}

std::optional<Message> Mailbox::receive()
{
    Message message;
    if (zmq_msg_recv(&message.frame_, inbox_.get(), ZMQ_DONTWAIT) == -1) {
        if (zmq_errno() == EAGAIN || zmq_errno() == EINTR) {
            return std::nullopt;
        }
        throw zmq_error("zmq_msg_recv");
    }
    return message;
}

bool Mailbox::forward(Message message)
{
    const auto next = message.advance();
    if (!next) {
        return false;
    }
    auto &channel = outbox(*next);
    channel.pending.push_back(std::move(message));
    flush(channel);
    pending_output_ |= !channel.pending.empty();
    return true;
}

bool alphanumeric(std::string_view text)
{
    return std::all_of(text.begin(), text.end(), [](char symbol) {
        return (symbol >= 'A' && symbol <= 'Z') || (symbol >= 'a' && symbol <= 'z')
            || (symbol >= '0' && symbol <= '9');
    });
}

} // namespace lab
