#pragma once

#include <giraffa/apps/app_registry.hxx>
#include <giraffa/vfs/launch_memory.hxx>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace giraffa::apps {

using ProcessId = std::int64_t;

struct LaunchRequest {
  std::string app_id;
  /// Always taken from a trusted AppManifest::exec.
  std::vector<std::string> argv;
  /// Added to / overriding the session's environment (e.g. GIRAFFA_DISPLAY).
  std::vector<std::pair<std::string, std::string>> env;
};

/// OS-agnostic process launcher HAL (POSIX posix_spawn, custom OS loader, test fake).
class IAppLauncher {
public:
  virtual ~IAppLauncher() = default;

  /// Starts the process without a shell. Returns its id, or nullopt on failure.
  [[nodiscard]] virtual std::optional<ProcessId>
  launch(const LaunchRequest &request) = 0;

  /// Collects exited children (no zombies in a long-running session).
  /// Returns how many were reaped. Never blocks.
  virtual std::size_t reap_exited() { return 0; }
};

/// posix_spawnp-based launcher; nullptr on platforms without it.
[[nodiscard]] std::unique_ptr<IAppLauncher> create_posix_launcher();

/// What reopening a `.giraffa-project` will start.
struct ProjectOpenPlan {
  std::vector<LaunchRequest> launches;
  /// app_ids from the project with no installed manifest (windows skipped).
  std::vector<std::string> unknown_apps;
};

/// Maps the project's native windows to launches through `registry` only.
/// One launch per window, or one per app for `single_instance` apps.
/// The snapshot's `restore_command` is ignored on purpose: the file may come
/// from anyone. Every launch gets GIRAFFA_DISPLAY=`display_socket`.
[[nodiscard]] ProjectOpenPlan plan_project_open(const vfs::ProjectSnapshot &snap,
                                                const AppRegistry &registry,
                                                std::string_view display_socket);

} // namespace giraffa::apps
