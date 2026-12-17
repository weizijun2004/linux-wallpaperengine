#include "EventLoop.h"

#include "WallpaperEngine/Logging/Log.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <limits>
#include <poll.h>
#include <sys/signalfd.h>
#include <unistd.h>

namespace WallpaperEngine::Application {

static_assert (EventLoop::READABLE == POLLIN, "EventLoop::READABLE must match POLLIN");
static_assert (EventLoop::WRITABLE == POLLOUT, "EventLoop::WRITABLE must match POLLOUT");

EventLoop::EventLoop () = default;

EventLoop::~EventLoop () {
    if (this->m_signalFd >= 0) {
	::close (this->m_signalFd);
	this->m_signalFd = -1;
    }
}

void EventLoop::blockTerminationSignals () {
    sigset_t mask {};
    sigemptyset (&mask);
    sigaddset (&mask, SIGINT);
    sigaddset (&mask, SIGTERM);

    if (pthread_sigmask (SIG_BLOCK, &mask, nullptr) != 0) {
	sLog.error ("Failed to block termination signals for signalfd");
    }
}

bool EventLoop::initSignalFd () {
    if (this->m_signalFd >= 0) {
	return true;
    }

    sigset_t mask {};
    sigemptyset (&mask);
    sigaddset (&mask, SIGINT);
    sigaddset (&mask, SIGTERM);

    // Ensure signals are blocked even if the caller did not call blockTerminationSignals() first.
    pthread_sigmask (SIG_BLOCK, &mask, nullptr);

    this->m_signalFd = ::signalfd (-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (this->m_signalFd < 0) {
	sLog.error ("Failed to create signalfd: ", std::strerror (errno));
	return false;
    }

    return true;
}

EventLoop::WaitResult EventLoop::wait (const std::vector<Watch>& watches, int timeoutMs) {
    WaitResult result {};

    std::vector<struct pollfd> pfds;
    std::vector<std::size_t> watchIndices;
    pfds.reserve (watches.size () + 1);
    watchIndices.reserve (watches.size () + 1);

    int signalPfdIndex = -1;
    if (this->m_signalFd >= 0) {
	signalPfdIndex = static_cast<int> (pfds.size ());
	pfds.push_back (pollfd { .fd = this->m_signalFd, .events = POLLIN, .revents = 0 });
	watchIndices.push_back (std::numeric_limits<std::size_t>::max ());
    }

    for (std::size_t i = 0; i < watches.size (); ++i) {
	if (watches[i].fd < 0) {
	    continue;
	}
	pfds.push_back (pollfd { .fd = watches[i].fd, .events = watches[i].events, .revents = 0 });
	watchIndices.push_back (i);
    }

    const int ret = ::poll (pfds.data (), static_cast<nfds_t> (pfds.size ()), timeoutMs);
    if (ret < 0) {
	if (errno != EINTR) {
	    sLog.error ("EventLoop poll() failed: ", std::strerror (errno));
	}
	return result;
    }

    if (ret == 0) {
	result.timedOut = true;
	return result;
    }

    result.readyCount = ret;

    if (signalPfdIndex >= 0 && (pfds[static_cast<std::size_t> (signalPfdIndex)].revents & POLLIN) != 0) {
	struct signalfd_siginfo siginfo {};
	while (true) {
	    const ssize_t bytes = ::read (this->m_signalFd, &siginfo, sizeof (siginfo));
	    if (bytes == static_cast<ssize_t> (sizeof (siginfo))) {
		result.signalReceived = true;
		result.signalNumber = static_cast<int> (siginfo.ssi_signo);
	    } else {
		break;
	    }
	}
    }

    for (std::size_t p = 0; p < pfds.size (); ++p) {
	if (static_cast<int> (p) == signalPfdIndex) {
	    continue;
	}
	if (pfds[p].revents == 0) {
	    continue;
	}
	const std::size_t watchIdx = watchIndices[p];
	if (watchIdx < watches.size () && watches[watchIdx].onReady) {
	    watches[watchIdx].onReady (pfds[p].revents);
	}
    }

    return result;
}

int EventLoop::timeoutMsUntil (TimePoint deadline, TimePoint now) {
    if (now >= deadline) {
	return 0;
    }

    const auto remainingUs = std::chrono::duration_cast<std::chrono::microseconds> (deadline - now).count ();
    if (remainingUs <= 0) {
	return 0;
    }

    const int64_t roundedMs = (remainingUs + 999) / 1000;
    constexpr int64_t kMaxInt = static_cast<int64_t> (std::numeric_limits<int>::max ());
    return static_cast<int> (std::min<int64_t> (std::max<int64_t> (1, roundedMs), kMaxInt));
}

} // namespace WallpaperEngine::Application
