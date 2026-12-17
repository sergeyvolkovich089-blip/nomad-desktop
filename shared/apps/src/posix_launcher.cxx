#include <giraffa/apps/launcher.hxx>

#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

extern char **environ;

namespace giraffa::apps {

namespace {

class PosixAppLauncher final : public IAppLauncher {
public:
  std::optional<ProcessId> launch(const LaunchRequest &request) override {
    if (request.argv.empty() || request.argv.front().empty()) {
      return std::nullopt;
    }

    // argv: plain strings, no shell interpretation at all.
    std::vector<char *> argv;
    argv.reserve(request.argv.size() + 1);
    for (const auto &a : request.argv) {
      argv.push_back(const_cast<char *>(a.c_str()));
    }
    argv.push_back(nullptr);

    // Environment: inherited, with request.env overriding same-named vars.
    std::vector<std::string> env_storage;
    for (char **e = environ; e != nullptr && *e != nullptr; ++e) {
      const std::string_view kv(*e);
      const auto eq = kv.find('=');
      const auto key = kv.substr(0, eq);
      const bool overridden =
          std::any_of(request.env.begin(), request.env.end(),
                      [&](const auto &p) { return p.first == key; });
      if (!overridden) {
        env_storage.emplace_back(kv);
      }
    }
    for (const auto &[k, v] : request.env) {
      env_storage.push_back(k + "=" + v);
    }
    std::vector<char *> envp;
    envp.reserve(env_storage.size() + 1);
    for (auto &s : env_storage) {
      envp.push_back(s.data());
    }
    envp.push_back(nullptr);

    pid_t pid = 0;
    const int rc = ::posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(),
                                  envp.data());
    if (rc != 0) {
      return std::nullopt;
    }
    m_Children.push_back(pid);
    return static_cast<ProcessId>(pid);
  }

  std::size_t reap_exited() override {
    std::size_t reaped = 0;
    std::erase_if(m_Children, [&](pid_t pid) {
      int status = 0;
      const pid_t r = ::waitpid(pid, &status, WNOHANG);
      if (r == pid || (r < 0 && errno == ECHILD)) {
        ++reaped;
        return true;
      }
      return false;
    });
    return reaped;
  }

private:
  std::vector<pid_t> m_Children;
};

} // namespace

std::unique_ptr<IAppLauncher> create_posix_launcher() {
  return std::make_unique<PosixAppLauncher>();
}

} // namespace giraffa::apps
