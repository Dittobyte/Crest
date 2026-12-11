// SPDX-License-Identifier: GPL-3.0-or-later
#include "sharing.h"

#include <array>
#include <charconv>
#include <chrono>

#if defined(_WIN32)
#include <windows.h>
#include <winhttp.h>
#else
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace nxrt::ach {
namespace {

#if defined(_WIN32)
class InternetHandle {
public:
    explicit InternetHandle(HINTERNET handle) : handle_(handle) {}
    ~InternetHandle() { if (handle_) WinHttpCloseHandle(handle_); }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
    operator HINTERNET() const { return handle_; }

private:
    HINTERNET handle_;
};

class SystemHttp final : public Http {
    HttpReply request(const std::string& url, const std::string* body, size_t limit) override {
        const std::wstring address(url.begin(), url.end());   // service URLs are ASCII
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof parts;
        parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
        if (!WinHttpCrackUrl(address.c_str(), static_cast<DWORD>(address.size()), 0, &parts)) return {};
        const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
        const auto proxy = secure ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY;
        const InternetHandle session(WinHttpOpen(L"Crest Achievements", proxy, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session || !WinHttpSetTimeouts(session, 5'000, 5'000, 10'000, 10'000)) return {};
        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        const InternetHandle connection(WinHttpConnect(session, host.c_str(), parts.nPort, 0));
        if (!connection) return {};
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
        const InternetHandle request(WinHttpOpenRequest(connection, body ? L"POST" : L"GET", path.c_str(), nullptr,
                                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                       secure ? WINHTTP_FLAG_SECURE : 0));
        if (!request) return {};
        DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof disabled)) return {};
        const DWORD length = body ? static_cast<DWORD>(body->size()) : 0;
        auto* payload = body ? const_cast<char*>(body->data()) : nullptr;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        if (!WinHttpSendRequest(request, body ? L"Content-Type: application/json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS,
                                body ? DWORD(-1) : 0, payload, length, length, 0) ||
            !WinHttpReceiveResponse(request, nullptr)) return {};
        DWORD status = 0, size = sizeof status;
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                 &status, &size, WINHTTP_NO_HEADER_INDEX)) return {};

        HttpReply reply{status, {}};
        std::array<char, 8192> buffer;
        while (std::chrono::steady_clock::now() < deadline) {
            DWORD read = 0;
            if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) return {};
            if (!read) return reply;
            if (read > limit - reply.body.size()) return {};
            reply.body.append(buffer.data(), read);
        }
        return {};
    }
};
#else
class FileDescriptor {
public:
    explicit FileDescriptor(int fd) : fd_(fd) {}
    ~FileDescriptor() { reset(); }
    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;
    int get() const { return fd_; }
    void reset() {
        if (fd_ >= 0) close(fd_);
        fd_ = -1;
    }

private:
    int fd_;
};

class SystemHttp final : public Http {
    HttpReply request(const std::string& url, const std::string* body, size_t limit) override {
        // Only curl gets the body, through stdin. No shell, curlrc, redirects or URLs on stdin.
        std::vector<std::string> args{
            "curl", "-q", "--silent", "--show-error", "--stderr", "/dev/null", "--fail-with-body",
            "--globoff", "--proto", "=https,http", "--noproxy", "localhost,127.0.0.1",
            "--connect-timeout", "5", "--max-time", "10",
            "--max-filesize", std::to_string(limit), "--write-out", "\n%{http_code}", "--url", url
        };
        std::unique_ptr<std::FILE, decltype(&std::fclose)> input(body ? std::tmpfile() : nullptr, std::fclose);
        if (body) {
            if (!input || std::fwrite(body->data(), 1, body->size(), input.get()) != body->size() ||
                std::fflush(input.get()) != 0 || std::fseek(input.get(), 0, SEEK_SET) != 0) return {};
            args.insert(args.end(), {"--header", "Content-Type: application/json", "--data-binary", "@-"});
        }
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);

        int pipe[2];
        if (pipe2(pipe, O_CLOEXEC) != 0) return {};
        FileDescriptor reader(pipe[0]), writer(pipe[1]);
        posix_spawn_file_actions_t actions;
        if (posix_spawn_file_actions_init(&actions) != 0) return {};
        const int stdin_action = input ? posix_spawn_file_actions_adddup2(&actions, fileno(input.get()), STDIN_FILENO)
                                      : posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        pid_t child = 0;
        const bool started = !stdin_action && !posix_spawn_file_actions_adddup2(&actions, writer.get(), STDOUT_FILENO) &&
            !posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1) &&
            posix_spawnp(&child, "curl", &actions, nullptr, argv.data(), environ) == 0;
        posix_spawn_file_actions_destroy(&actions);
        if (!started) return {};
        writer.reset();
        input.reset();

        std::string output;
        std::array<char, 8192> buffer;
        bool complete = false;
        for (;;) {
            const auto n = read(reader.get(), buffer.data(), buffer.size());
            if (!n) {
                complete = true;
                break;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 || output.size() + static_cast<size_t>(n) > limit + 4) break;
            output.append(buffer.data(), static_cast<size_t>(n));
        }
        if (!complete) kill(child, SIGKILL);
        reader.reset();
        int exit_status = 0;
        pid_t result;
        do result = waitpid(child, &exit_status, 0); while (result < 0 && errno == EINTR);
        // --fail-with-body returns 22 for an HTTP error, retaining its status and body.
        if (!complete || result != child || !WIFEXITED(exit_status) ||
            (WEXITSTATUS(exit_status) != 0 && WEXITSTATUS(exit_status) != 22) || output.size() < 4) return {};

        const auto size = output.size() - 4;
        const auto end = output.data() + output.size();
        unsigned status{};
        const auto parsed = std::from_chars(output.data() + size + 1, end, status);
        if (output[size] != '\n' || parsed.ec != std::errc{} || parsed.ptr != end || status < 100) return {};
        output.resize(size);
        return {status, std::move(output)};
    }
};
#endif

}  // namespace

std::unique_ptr<Http> system_http() { return std::make_unique<SystemHttp>(); }

}  // namespace nxrt::ach
