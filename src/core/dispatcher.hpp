#pragma once

#include <unordered_map>
#include <sys/epoll.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <sys/timerfd.h>
#include <sys/eventfd.h>
#include <chrono>
#include <string>
#include <utility>
#include <hierro/core/status.hpp>

namespace ura {

template<int MAXEVENTS>
class Dispatcher {
public:
  static hierro::StatusOr<std::unique_ptr<Dispatcher<MAXEVENTS>>> init() {
    auto dispatcher = std::make_unique<Dispatcher<MAXEVENTS>>();
    dispatcher->fd = epoll_create1(0);
    if (dispatcher->fd == -1) {
      return hierro::IoError(
        "epoll_create1 failed: " + std::string(std::strerror(errno))
      );
    }
    return dispatcher;
  }

  ~Dispatcher() {
    this->remove_task(this->wakeup_fd);
    if (this->fd != -1)
      close(this->fd);
  }

  hierro::Status init_wakeup() {
    this->wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (this->wakeup_fd == -1) {
      return hierro::IoError(
        "eventfd failed: " + std::string(std::strerror(errno))
      );
    }
    auto fd = this->wakeup_fd;
    auto status = this->add_task(fd, [this, fd]() {
      uint64_t value = 0;
      (void)read(fd, &value, sizeof(value));
      return true;
    });
    if (!status) {
      close(fd);
      this->wakeup_fd = -1;
    }
    return status;
  }

  void wakeup() {
    if (this->wakeup_fd == -1)
      return;
    uint64_t value = 1;
    (void)write(this->wakeup_fd, &value, sizeof(value));
  }

  hierro::Status dispatch() {
    int nfds = epoll_wait(this->fd, this->events.data(), MAXEVENTS, -1);
    if (nfds == -1) {
      if (errno == EINTR)
        return hierro::Ok();
      return hierro::IoError(
        "epoll_wait failed: " + std::string(std::strerror(errno))
      );
    }
    for (int i = 0; i < nfds; i++) {
      auto current_fd = this->events[i].data.fd;
      if (this->tasks.contains(current_fd)) {
        auto task = this->tasks[current_fd];
        if (!task())
          return hierro::Internal("event-loop task failed");
      }
    }
    return hierro::Ok();
  }

  hierro::Status add_task(int fd, std::function<bool()> callback) {
    epoll_event event {};
    event.events = EPOLLIN;
    event.data.fd = fd;
    if (epoll_ctl(this->fd, EPOLL_CTL_ADD, fd, &event) == -1) {
      return hierro::IoError(
        "epoll_ctl(EPOLL_CTL_ADD) failed: " + std::string(std::strerror(errno))
      );
    }
    this->tasks[fd] = std::move(callback);
    return hierro::Ok();
  }

  void remove_task(int fd) {
    if (!this->tasks.contains(fd))
      return;
    epoll_ctl(this->fd, EPOLL_CTL_DEL, fd, nullptr);
    this->tasks.erase(fd);
    close(fd);
  }

  template<typename Rep, typename Period>
  int set_timeout(
    std::function<void()> callback,
    std::chrono::duration<Rep, Period> timeout
  ) {
    auto fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK);
    if (fd == -1)
      return -1;

    auto secs = std::chrono::duration_cast<std::chrono::seconds>(timeout);
    auto nsecs =
      std::chrono::duration_cast<std::chrono::nanoseconds>(timeout - secs);

    itimerspec timer_spec = {};
    timer_spec.it_value.tv_sec = secs.count();
    timer_spec.it_value.tv_nsec = nsecs.count();

    // flag 0 means relative time
    auto ret = timerfd_settime(fd, 0, &timer_spec, nullptr);
    if (ret == -1) {
      close(fd);
      return -1;
    }

    if (!this->add_task(fd, [=, this]() {
          uint64_t expirations;
          if (read(fd, &expirations, sizeof(expirations)) > 0) {
            callback();
          }
          this->remove_task(fd);
          return true;
        })) {
      close(fd);
      return -1;
    }

    return fd;
  }

  void clear_timer(int fd) {
    if (!this->is_task_active(fd))
      return;
    itimerspec clear = {};
    timerfd_settime(fd, 0, &clear, nullptr);
    this->remove_task(fd);
  }

  template<typename Rep, typename Period>
  int set_interval(
    std::function<void()> callback,
    std::chrono::duration<Rep, Period> interval
  ) {
    auto fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK);
    if (fd == -1)
      return -1;

    auto secs = std::chrono::duration_cast<std::chrono::seconds>(interval);
    auto nsecs =
      std::chrono::duration_cast<std::chrono::nanoseconds>(interval - secs);

    itimerspec timer_spec = {};
    timer_spec.it_value.tv_sec = secs.count();
    timer_spec.it_value.tv_nsec = nsecs.count();
    timer_spec.it_interval.tv_sec = secs.count();
    timer_spec.it_interval.tv_nsec = nsecs.count();

    // flag 0 means relative time
    auto ret = timerfd_settime(fd, 0, &timer_spec, nullptr);
    if (ret == -1) {
      close(fd);
      return -1;
    }

    if (!this->add_task(fd, [=]() {
          uint64_t expirations;
          if (read(fd, &expirations, sizeof(expirations)) > 0) {
            callback();
          }
          return true;
        })) {
      close(fd);
      return -1;
    }

    return fd;
  }

  bool is_task_active(int fd) {
    return this->tasks.contains(fd);
  }

private:
  int fd = -1;
  int wakeup_fd = -1;
  std::array<epoll_event, MAXEVENTS> events;
  std::unordered_map<int, std::function<bool()>> tasks;
};

} // namespace ura
