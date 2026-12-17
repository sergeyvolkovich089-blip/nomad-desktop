#include <giraffa/apps/launcher.hxx>

#include <algorithm>

namespace giraffa::apps {

#if !defined(GIRAFFA_HAS_POSIX_LAUNCHER)
std::unique_ptr<IAppLauncher> create_posix_launcher() { return nullptr; }
#endif

ProjectOpenPlan plan_project_open(const vfs::ProjectSnapshot &snap,
                                  const AppRegistry &registry,
                                  std::string_view display_socket) {
  ProjectOpenPlan plan;
  std::vector<std::string> started_single;

  for (const auto &w : snap.native_windows) {
    if (!w.is_native || w.app_id.empty()) {
      continue;
    }
    const AppManifest *m = registry.find(w.app_id);
    if (m == nullptr) {
      if (std::find(plan.unknown_apps.begin(), plan.unknown_apps.end(),
                    w.app_id) == plan.unknown_apps.end()) {
        plan.unknown_apps.push_back(w.app_id);
      }
      continue;
    }
    if (m->single_instance) {
      if (std::find(started_single.begin(), started_single.end(), m->id) !=
          started_single.end()) {
        continue;
      }
      started_single.push_back(m->id);
    }
    LaunchRequest rq;
    rq.app_id = m->id;
    rq.argv = m->exec; // never w.restore_command: untrusted document data
    if (!display_socket.empty()) {
      rq.env.emplace_back("GIRAFFA_DISPLAY", std::string(display_socket));
    }
    plan.launches.push_back(std::move(rq));
  }
  return plan;
}

} // namespace giraffa::apps
