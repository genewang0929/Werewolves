#include <gtest/gtest.h>

#include <chrono>
#include <thread>

#include "../utils/temp_dir.h"
#include "async_communication.h"

// test init and shutdown
TEST(AsyncCommunicationTest, InitializeShutdown) {
  testutils::TempDir tmp;
  auto server = werewolf::make_server_async_communication(true, tmp.path());
  ASSERT_TRUE(server->initialize(2));
  server->shutdown();
}

// test player -> server (client sends, server receives via reader thread)
TEST(AsyncCommunicationTest, ClientToServer) {
  testutils::TempDir tmp;
  auto server = werewolf::make_server_async_communication(true, tmp.path());
  auto client = werewolf::make_client_async_communication(tmp.path());

  ASSERT_TRUE(server->initialize(1));
  ASSERT_TRUE(client->initialize(0));

  std::thread player([&]() { client->send("hello"); });

  std::optional<std::string> msg;
  for (int i = 0; i < 20; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    msg = server->recv(0);
    if (msg) break;
  }

  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(msg.value(), "hello");

  player.join();
  client->shutdown();
  server->shutdown();
}

// test server -> player (server sends, client receives via reader thread)
TEST(AsyncCommunicationTest, ServerToClient) {
  testutils::TempDir tmp;
  auto server = werewolf::make_server_async_communication(true, tmp.path());
  auto client = werewolf::make_client_async_communication(tmp.path());

  ASSERT_TRUE(server->initialize(1));
  ASSERT_TRUE(client->initialize(0));

  std::thread sender([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    server->send(0, "vote");
  });

  std::optional<std::string> msg;
  for (int i = 0; i < 20; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    msg = client->recv();
    if (msg) break;
  }

  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(msg.value(), "vote");

  sender.join();
  client->shutdown();
  server->shutdown();
}

// multiple messages arrive in send order
TEST(AsyncCommunicationTest, MultipleMessages) {
  testutils::TempDir tmp;
  auto server = werewolf::make_server_async_communication(true, tmp.path());
  auto client = werewolf::make_client_async_communication(tmp.path());

  ASSERT_TRUE(server->initialize(1));
  ASSERT_TRUE(client->initialize(0));

  std::thread sender([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    server->send(0, "hello2");
    server->send(0, "hello1");
    server->send(0, "hello0");
  });

  // wait until at least one message arrives
  std::optional<std::string> msg;
  for (int i = 0; i < 20; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    msg = client->recv();
    if (msg) break;
  }

  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(msg.value(), "hello2");

  // the remaining two should be buffered already
  msg = client->recv();
  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(msg.value(), "hello1");

  msg = client->recv();
  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(msg.value(), "hello0");

  sender.join();
  client->shutdown();
  server->shutdown();
}

// broadcast reaches every slot
TEST(AsyncCommunicationTest, BroadcastSendsToAllSlots) {
  testutils::TempDir tmp;
  auto server = werewolf::make_server_async_communication(true, tmp.path());
  auto client0 = werewolf::make_client_async_communication(tmp.path());
  auto client1 = werewolf::make_client_async_communication(tmp.path());

  ASSERT_TRUE(server->initialize(2));
  ASSERT_TRUE(client0->initialize(0));
  ASSERT_TRUE(client1->initialize(1));

  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  server->broadcast("hello all", {0, 1});

  std::optional<std::string> msg0, msg1;
  for (int i = 0; i < 20; ++i) {
    if (!msg0) msg0 = client0->recv();
    if (!msg1) msg1 = client1->recv();
    if (msg0 && msg1) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }

  ASSERT_TRUE(msg0.has_value());
  EXPECT_EQ(msg0.value(), "hello all");

  ASSERT_TRUE(msg1.has_value());
  EXPECT_EQ(msg1.value(), "hello all");

  client0->shutdown();
  client1->shutdown();
  server->shutdown();
}
