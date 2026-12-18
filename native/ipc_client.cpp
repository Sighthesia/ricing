// Minimal Linux client: do not load the UI stack on each key press.
#include "ipc_protocol.h"
#include <cerrno>
#include <cstdio>
#include <poll.h>
#include <unistd.h>

int main(int argc, char **argv) try {
    if (argc < 3 || argc > 4) {
        std::fputs("usage: afloat-native-ipc TARGET METHOD [ARG]\n", stderr);
        return 64;
    }
    for (int i = 1; i < argc; ++i) {
        if (!*argv[i] || std::strpbrk(argv[i], " \t\r\n"))
            return 64;
    }
    const bool withArgument = argc == 4;
    if (withArgument && !ipc::validToken(argv[3], ipc::maxArgument)) {
        std::fputs("afloat-native-ipc: invalid argument\n", stderr);
        return 64;
    }
    auto address = ipc::endpoint();
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    // Linux autobind gives this invocation a private reply address, without
    // creating a filesystem entry. connect pins the peer for this request.
    sockaddr_un local{};
    local.sun_family = AF_UNIX;
    if (fd < 0 || bind(fd, reinterpret_cast<sockaddr *>(&local), sizeof(local.sun_family)) < 0 ||
        connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) {
        std::perror("afloat-native-ipc: unavailable");
        return 69;
    }
    const std::string version = withArgument ? "v2" : "v1";
    const std::string prefix = version + " " + std::to_string(getpid()) + " ";
    std::string packet = prefix + argv[1] + " " + argv[2];
    if (withArgument)
        packet += std::string(" ") + argv[3];
    if (packet.size() > (withArgument ? ipc::maxPacket : ipc::maxLegacyPacket))
        return 64;
    if (send(fd, packet.data(), packet.size(), 0) < 0) {
        std::perror("afloat-native-ipc: send");
        return 74;
    }
    pollfd watch{fd, POLLIN, 0};
    if (poll(&watch, 1, 2000) <= 0 || !(watch.revents & POLLIN)) {
        std::fputs("afloat-native-ipc: no receipt; outcome unknown, not retrying\n", stderr);
        return 75;
    }
    char buffer[4096];
    const auto size = recv(fd, buffer, sizeof(buffer), MSG_TRUNC);
    if (size < 0 || size > static_cast<ssize_t>(sizeof(buffer)))
        throw std::runtime_error("invalid receipt size");
    std::string_view reply(buffer, size);
    const std::string legacyPrefix = "v1 " + std::to_string(getpid()) + " ";
    if (withArgument && reply == legacyPrefix + "error version") {
        std::fputs("afloat-native-ipc: server does not support v2 arguments\n", stderr);
        return 76;
    }
    if (!reply.starts_with(prefix))
        throw std::runtime_error("unexpected protocol or request id");
    reply.remove_prefix(prefix.size());
    if (reply == "ok")
        return 0;
    if (reply.starts_with("ok ")) {
        std::puts(std::string(reply.substr(3)).c_str());
        return 0;
    }
    std::fprintf(stderr, "afloat-native-ipc: %.*s\n", int(reply.size()), reply.data());
    return 76;
} catch (const std::exception &error) {
    std::fprintf(stderr, "afloat-native-ipc: %s\n", error.what());
    return 76;
}
