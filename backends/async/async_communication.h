#pragma once

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#include "pipe_communication.h"
#include "werewolf/client_communication.h"
#include "werewolf/server_communication.h"

namespace werewolf {

// Async server-side backend.
// A Reader thread uses epoll() to watch all player-to-server FDs and pushes
// complete messages into per-slot inbound queues.  A Writer thread drains
// per-slot outbound queues and writes to server-to-player FDs.
// recv(slot) and send(slot,msg) are non-blocking queue operations.
class AsyncServerCommunication : public IServerCommunication {
 public:
  explicit AsyncServerCommunication(
      bool create_fifos = false,
      std::string pipe_root = "/home/moderator/pipes/");
  ~AsyncServerCommunication() override;

  bool initialize(int num_slots) override;
  void shutdown() override;
  bool send(int slot, const std::string& msg) override;
  std::optional<std::string> recv(int slot) override;

 private:
  PipeFifoHelper helper_;
  std::atomic<bool> alive_{false};
  int wakeup_fd_ = -1;  // eventfd used to unblock ReaderLoop on shutdown

  // per-slot inbound: reader thread → game
  std::vector<std::queue<std::string>> inbound_;
  std::vector<std::mutex> inbound_mu_;

  // per-slot outbound: game → writer thread
  std::vector<std::queue<std::string>> outbound_;
  std::vector<std::mutex> outbound_mu_;
  std::condition_variable writer_cv_;
  std::mutex writer_cv_mu_;

  std::thread reader_thread_;
  std::thread writer_thread_;

  void ReaderLoop();
  void WriterLoop();
};

// Async client-side backend.
// Symmetric to AsyncServerCommunication but manages a single slot.
class AsyncClientCommunication : public IClientCommunication {
 public:
  explicit AsyncClientCommunication(
      std::string pipe_root = "/home/moderator/pipes/");
  ~AsyncClientCommunication() override;

  bool initialize(int slot_num) override;
  void shutdown() override;
  bool send(const std::string& msg) override;
  std::optional<std::string> recv() override;

 private:
  int player_id_ = -1;
  PipeFifoHelper helper_;
  std::atomic<bool> alive_{false};
  int wakeup_fd_ = -1;  // eventfd used to unblock ReaderLoop on shutdown

  std::queue<std::string> inbound_;
  std::mutex inbound_mu_;

  std::queue<std::string> outbound_;
  std::mutex outbound_mu_;
  std::condition_variable writer_cv_;
  std::mutex writer_cv_mu_;

  std::thread reader_thread_;
  std::thread writer_thread_;

  void ReaderLoop();
  void WriterLoop();
};

std::unique_ptr<IServerCommunication> make_server_async_communication(
    bool create_fifos = false,
    const std::string& pipe_root = "/home/moderator/pipes/");

std::unique_ptr<IClientCommunication> make_client_async_communication(
    const std::string& pipe_root = "/home/moderator/pipes/");

}  // namespace werewolf
