#include <memory>

#include "async_communication.h"
#include "werewolf/frontends/async/server_types.h"
#include "werewolf/server_communication.h"

namespace {
werewolf::frontends::ServerCommunicationFactory makeAsyncServerFactory() {
  return [](const werewolf::frontends::ServerOptions& options)
             -> std::unique_ptr<werewolf::IServerCommunication> {
    return werewolf::make_server_async_communication(options.create_fifos,
                                                     options.pipe_root);
  };
}
}  // namespace

int main(int argc, char* argv[]) {
  auto options = werewolf::frontends::ParseServerArgs(argc, argv);
  if (options.show_help) {
    werewolf::frontends::PrintServerUsage(argv[0]);
    return 0;
  }
  return werewolf::frontends::RunServer(options, makeAsyncServerFactory());
}
