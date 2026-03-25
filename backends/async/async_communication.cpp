#include "async_communication.h"

#include <poll.h>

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

  alive_.store(true);
  reader_thread_ = std::thread(&AsyncServerCommunication::ReaderLoop, this);
  writer_thread_ = std::thread(&AsyncServerCommunication::WriterLoop, this);
  return true;
}

void AsyncServerCommunication::shutdown() {
  if (!alive_.exchange(false)) return;  // already shut down

  // wake writer so it can exit
  writer_cv_.notify_all();

  if (reader_thread_.joinable()) reader_thread_.join();
  if (writer_thread_.joinable()) writer_thread_.join();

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
  std::vector<struct pollfd> fds(n);

  while (alive_) {
    for (int i = 0; i < n; ++i) {
      fds[i].fd = helper_.get_p2s_fd(i);
      fds[i].events = POLLIN;
      fds[i].revents = 0;
    }

    int ready = poll(fds.data(), static_cast<nfds_t>(n), /*timeout_ms=*/10);
    if (ready <= 0) continue;

    for (int i = 0; i < n; ++i) {
      if (!(fds[i].revents & POLLIN)) continue;
      // drain all complete lines available for this slot
      while (alive_) {
        auto msg = helper_.read_p2s(i);
        if (!msg) break;
        std::lock_guard<std::mutex> lk(inbound_mu_[i]);
        inbound_[i].push(std::move(*msg));
      }
    }
  }
}

void AsyncServerCommunication::WriterLoop() {
  const int n = helper_.get_num_slots();

  while (alive_) {
    {
      std::unique_lock<std::mutex> lk(writer_cv_mu_);
      writer_cv_.wait_for(lk, std::chrono::milliseconds(10));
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

  alive_.store(true);
  reader_thread_ = std::thread(&AsyncClientCommunication::ReaderLoop, this);
  writer_thread_ = std::thread(&AsyncClientCommunication::WriterLoop, this);
  return true;
}

void AsyncClientCommunication::shutdown() {
  if (!alive_.exchange(false)) return;

  writer_cv_.notify_all();

  if (reader_thread_.joinable()) reader_thread_.join();
  if (writer_thread_.joinable()) writer_thread_.join();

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
  struct pollfd pfd;
  pfd.fd = helper_.get_s2p_fd(player_id_);
  pfd.events = POLLIN;

  while (alive_) {
    pfd.revents = 0;
    int ready = poll(&pfd, 1, /*timeout_ms=*/10);
    if (ready <= 0) continue;

    if (pfd.revents & POLLIN) {
      while (alive_) {
        auto msg = helper_.read_s2p(player_id_);
        if (!msg) break;
        std::lock_guard<std::mutex> lk(inbound_mu_);
        inbound_.push(std::move(*msg));
      }
    }
  }
}

void AsyncClientCommunication::WriterLoop() {
  while (alive_) {
    {
      std::unique_lock<std::mutex> lk(writer_cv_mu_);
      writer_cv_.wait_for(lk, std::chrono::milliseconds(10));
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
