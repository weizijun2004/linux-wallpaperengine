#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <vector>

namespace WallpaperEngine::Application {

/**
 * Lightweight Linux poll()-based I/O multiplexer (Reactor).
 *
 * Watches file descriptors (Wayland display, signalfd, and future D-Bus/PipeWire/IPC fds)
 * together with a deadline timeout in a single kernel sleep, waking immediately on any
 * OS event or when the next scheduled timer expires.
 */
class EventLoop {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    static constexpr short READABLE = 0x0001; // matches POLLIN
    static constexpr short WRITABLE = 0x0004; // matches POLLOUT

    struct Watch {
	int fd = -1;
	short events = 0;
	std::function<void (short revents)> onReady {};
    };

    struct WaitResult {
	bool signalReceived = false;
	int signalNumber = 0;
	bool timedOut = false;
	int readyCount = 0;
    };

    EventLoop ();
    ~EventLoop ();

    EventLoop (const EventLoop&) = delete;
    EventLoop& operator= (const EventLoop&) = delete;

    /**
     * Blocks SIGINT and SIGTERM on the calling thread so all subsequently spawned
     * threads inherit the mask and termination signals are delivered synchronously
     * via signalfd instead of async signal handlers.
     */
    static void blockTerminationSignals ();

    /**
     * Creates the internal signalfd for SIGINT and SIGTERM.
     */
    bool initSignalFd ();

    /**
     * Polls all watches plus the internal signalfd until:
     *   - a watched fd becomes ready,
     *   - SIGINT/SIGTERM is received on signalfd, or
     *   - `timeoutMs` milliseconds elapse (-1 = indefinite, 0 = non-blocking check).
     */
    WaitResult wait (const std::vector<Watch>& watches, int timeoutMs);

    /**
     * Converts a steady_clock deadline into a poll() timeout in milliseconds,
     * rounding sub-millisecond positive remainders up to 1 ms to prevent busy-spinning.
     */
    static int timeoutMsUntil (TimePoint deadline, TimePoint now = Clock::now ());

private:
    int m_signalFd = -1;
};

} // namespace WallpaperEngine::Application
