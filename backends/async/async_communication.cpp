#include "async_communication.h"

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <chrono>
#include <thread>

namespace werewolf {

// ─── AsyncServerCommunication ────────────────────────────────────────────────

AsyncServerCommunication::AsyncServerCommunication(bool create_fifos,
                                                   std::string pipe_root)
    : helper_(create_fifos, std::move(pipe_root)) {}

AsyncServerCommunication::~AsyncServerCommunication() { shutdown(); }

bool AsyncServerCommunication::initialize(int num_slots) {
  if (!helper_.open_pipes(num_slots)) return false;

  inbound_.resize(num_slots);
  inbound_mu_ = std::vector<std::mutex>(num_slots);
  outbound_.resize(num_slots);
  outbound_mu_ = std::vector<std::mutex>(num_slots);

  wakeup_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (wakeup_fd_ < 0) return false;

  alive_.store(true);
  reader_thread_ = std::thread(&AsyncServerCommunication::ReaderLoop, this);
  writer_thread_ = std::thread(&AsyncServerCommunication::WriterLoop, this);
  return true;
}

void AsyncServerCommunication::shutdown() {
  if (!alive_.exchange(false)) return;  // already shut down

  // wake ReaderLoop via eventfd, WriterLoop via condition variable
  uint64_t val = 1;
  write(wakeup_fd_, &val, sizeof(val));
  writer_cv_.notify_all();

  if (reader_thread_.joinable()) reader_thread_.join();
  if (writer_thread_.joinable()) writer_thread_.join();

  close(wakeup_fd_);
  wakeup_fd_ = -1;
  helper_.close_pipes();
}

bool AsyncServerCommunication::send(int slot, const std::string& msg) {
  if (!alive_) return false;
  {
    std::lock_guard<std::mutex> lk(outbound_mu_[slot]);
    outbound_[slot].push(msg);
  }
  writer_cv_.notify_one();
  return true;
}

std::optional<std::string> AsyncServerCommunication::recv(int slot) {
  std::lock_guard<std::mutex> lk(inbound_mu_[slot]);
  if (inbound_[slot].empty()) return std::nullopt;
  std::string msg = inbound_[slot].front();
  inbound_[slot].pop();
  return msg;
}

void AsyncServerCommunication::ReaderLoop() {
  const int n = helper_.get_num_slots();

  int epfd = epoll_create1(EPOLL_CLOEXEC);

  // Register all player-to-server fds; store slot index in data.u32
  for (int i = 0; i < n; ++i) {
    struct epoll_event ev;
    ev.events = EPOLLIN;
    ev.data.u32 = static_cast<uint32_t>(i);
    epoll_ctl(epfd, EPOLL_CTL_ADD, helper_.get_p2s_fd(i), &ev);
  }

  // Register wakeup fd; sentinel value n signals shutdown
  struct epoll_event wev;
  wev.events = EPOLLIN;
  wev.data.u32 = static_cast<uint32_t>(n);
  epoll_ctl(epfd, EPOLL_CTL_ADD, wakeup_fd_, &wev);

  std::vector<struct epoll_event> ready(n + 1);

  while (alive_) {
    int nready = epoll_wait(epfd, ready.data(), n + 1, /*timeout_ms=*/-1);
    if (nready <= 0) continue;

    for (int e = 0; e < nready; ++e) {
      uint32_t slot = ready[e].data.u32;

      if (slot == static_cast<uint32_t>(n)) goto done;  // wakeup fd

      while (alive_) {
        auto msg = helper_.read_p2s(static_cast<int>(slot));
        if (!msg) break;
        std::lock_guard<std::mutex> lk(inbound_mu_[slot]);
        inbound_[slot].push(std::move(*msg));
      }
    }
  }
done:
  close(epfd);
}

void AsyncServerCommunication::WriterLoop() {
  const int n = helper_.get_num_slots();

  while (alive_) {
    {
      std::unique_lock<std::mutex> lk(writer_cv_mu_);
      // wait_for: notifications from send() handle the normal case;
      // the 100ms timeout is a backstop for the shutdown race (alive_
      // set false + notify_all() could be missed if we haven't entered
      // wait yet).
      writer_cv_.wait_for(lk, std::chrono::milliseconds(100),
                          [this] { return !alive_; });
    }
    for (int i = 0; i < n; ++i) {
      while (true) {
        std::string msg;
        {
          std::lock_guard<std::mutex> lk(outbound_mu_[i]);
          if (outbound_[i].empty()) break;
          msg = outbound_[i].front();
          outbound_[i].pop();
        }
        helper_.write_s2p(i, msg);
      }
    }
  }
}

// ─── AsyncClientCommunication ────────────────────────────────────────────────

AsyncClientCommunication::AsyncClientCommunication(std::string pipe_root)
    : helper_(false, std::move(pipe_root)) {}

AsyncClientCommunication::~AsyncClientCommunication() { shutdown(); }

bool AsyncClientCommunication::initialize(int slot_num) {
  player_id_ = slot_num;
  if (!helper_.open_pipes(slot_num + 1)) return false;

  wakeup_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (wakeup_fd_ < 0) return false;

  alive_.store(true);
  reader_thread_ = std::thread(&AsyncClientCommunication::ReaderLoop, this);
  writer_thread_ = std::thread(&AsyncClientCommunication::WriterLoop, this);
  return true;
}

void AsyncClientCommunication::shutdown() {
  if (!alive_.exchange(false)) return;

  uint64_t val = 1;
  write(wakeup_fd_, &val, sizeof(val));
  writer_cv_.notify_all();

  if (reader_thread_.joinable()) reader_thread_.join();
  if (writer_thread_.joinable()) writer_thread_.join();

  close(wakeup_fd_);
  wakeup_fd_ = -1;
  helper_.close_pipes();
}

bool AsyncClientCommunication::send(const std::string& msg) {
  if (!alive_) return false;
  {
    std::lock_guard<std::mutex> lk(outbound_mu_);
    outbound_.push(msg);
  }
  writer_cv_.notify_one();
  return true;
}

std::optional<std::string> AsyncClientCommunication::recv() {
  std::lock_guard<std::mutex> lk(inbound_mu_);
  if (inbound_.empty()) return std::nullopt;
  std::string msg = inbound_.front();
  inbound_.pop();
  return msg;
}

void AsyncClientCommunication::ReaderLoop() {
  int epfd = epoll_create1(EPOLL_CLOEXEC);

  struct epoll_event ev;
  ev.events = EPOLLIN;
  ev.data.u32 = 0;  // player pipe
  epoll_ctl(epfd, EPOLL_CTL_ADD, helper_.get_s2p_fd(player_id_), &ev);

  struct epoll_event wev;
  wev.events = EPOLLIN;
  wev.data.u32 = 1;  // wakeup sentinel
  epoll_ctl(epfd, EPOLL_CTL_ADD, wakeup_fd_, &wev);

  struct epoll_event ready[2];

  while (alive_) {
    int nready = epoll_wait(epfd, ready, 2, /*timeout_ms=*/-1);
    if (nready <= 0) continue;

    for (int e = 0; e < nready; ++e) {
      if (ready[e].data.u32 == 1) goto done;  // wakeup fd

      while (alive_) {
        auto msg = helper_.read_s2p(player_id_);
        if (!msg) break;
        std::lock_guard<std::mutex> lk(inbound_mu_);
        inbound_.push(std::move(*msg));
      }
    }
  }
done:
  close(epfd);
}

void AsyncClientCommunication::WriterLoop() {
  while (alive_) {
    {
      std::unique_lock<std::mutex> lk(writer_cv_mu_);
      writer_cv_.wait_for(lk, std::chrono::milliseconds(100),
                          [this] { return !alive_; });
    }
    while (true) {
      std::string msg;
      {
        std::lock_guard<std::mutex> lk(outbound_mu_);
        if (outbound_.empty()) break;
        msg = outbound_.front();
        outbound_.pop();
      }
      helper_.write_p2s(player_id_, msg);
    }
  }
}

// ─── Factories ───────────────────────────────────────────────────────────────

std::unique_ptr<IServerCommunication> make_server_async_communication(
    bool create_fifos, const std::string& pipe_root) {
  return std::make_unique<AsyncServerCommunication>(create_fifos, pipe_root);
}

std::unique_ptr<IClientCommunication> make_client_async_communication(
    const std::string& pipe_root) {
  return std::make_unique<AsyncClientCommunication>(pipe_root);
}

}  // namespace werewolf
