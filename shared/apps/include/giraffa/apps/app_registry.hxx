#pragma once

#include <giraffa/vfs/vfs_backend.hxx>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace giraffa::apps {

/// Declarative application manifest (`<app_id>.giraffa-app`):
///
///   [app]
///   id = "giraffa-filer"
///   name = "Filer"
///   icon = "folder"
///   exec = ["/usr/lib/giraffa/giraffa_filer"]
///   accepts = ["giraffa/fs.dir"]
///   state_persistence = true
///   single_instance = false
///
/// Manifests are trusted only because of WHERE they live (the system apps
/// directory). `exec` is the only command the session ever runs for an app_id;
/// commands found in documents such as `.giraffa-project` are never executed.
struct AppManifest {
  std::string id;
  std::string name;
  std::string icon;
  /// argv; exec[0] is a path or a program name looked up in PATH. No shell.
  std::vector<std::string> exec;
  /// Giraffa/MIME types the app can open (file associations, Powerbox targets).
  std::vector<std::string> accepts;
  bool state_persistence = false;
  /// Relaunching a project starts at most one process for this app.
  bool single_instance = false;
  /// File the manifest was loaded from (diagnostics).
  std::string source_path;

  /// Returns std::nullopt when `[app] id` or `exec` is missing.
  [[nodiscard]] static std::optional<AppManifest> parse(std::string_view text);
};

/// Installed applications, loaded from one or more trusted manifest directories.
class AppRegistry {
public:
  /// Loads every `*.giraffa-app` in `dir`. Later manifests do not replace an
  /// already registered id. Returns the number of manifests added.
  std::size_t load_dir(const vfs::IVfsBackend &vfs, std::string_view dir);

  /// Adds `m` unless its id is already registered.
  bool add(AppManifest m);

  [[nodiscard]] const AppManifest *find(std::string_view app_id) const noexcept;

  /// Apps whose `accepts` contains `type` (exact match), in registration order.
  [[nodiscard]] std::vector<const AppManifest *>
  apps_for_type(std::string_view type) const;

  [[nodiscard]] const std::vector<AppManifest> &all() const noexcept {
    return m_Apps;
  }

private:
  std::vector<AppManifest> m_Apps;
};

} // namespace giraffa::apps
