#include <giraffa/vfs/trash_policy.hxx>

#include <atomic>
#include <utility>

namespace giraffa::vfs {

namespace {

std::string basename_str(std::string_view path) {
  const std::size_t pos = path.rfind('/');
  return (pos == std::string_view::npos) ? std::string(path)
                                         : std::string(path.substr(pos + 1));
}

// ============================================================================
// 1. SuffixTrashPolicy: `file.txt` -> `file.txt.trashed` (100% portable!)
// ============================================================================
class SuffixTrashPolicy final : public ITrashPolicy {
public:
  SuffixTrashPolicy(IVfsBackend &vfs, std::string suffix)
      : m_Vfs(vfs), m_Suffix(std::move(suffix)) {}

  std::string_view policy_name() const noexcept override { return "suffix"; }

  std::optional<TrashedItem> move_to_trash(std::string_view path) override {
    if (!m_Vfs.exists(path) || is_trashed(path)) {
      return std::nullopt;
    }
    std::string dst = std::string(path) + m_Suffix;
    if (!m_Vfs.rename(path, dst)) {
      return std::nullopt;
    }
    TrashedItem item;
    item.original_path = std::string(path);
    item.storage_path = std::move(dst);
    item.display_name = basename_str(path);
    item.policy_name = "suffix";
    return item;
  }

  bool restore(const TrashedItem &item) override {
    if (!m_Vfs.exists(item.storage_path)) {
      return false;
    }
    return m_Vfs.rename(item.storage_path, item.original_path);
  }

  bool is_trashed(std::string_view path) const override {
    return path.size() > m_Suffix.size() && path.ends_with(m_Suffix);
  }

  std::vector<TrashedItem>
  list_trashed(std::string_view dir_path) const override {
    std::vector<TrashedItem> out;
    for (const auto &e : m_Vfs.list_dir(dir_path)) {
      if (is_trashed(e.full_path)) {
        TrashedItem item;
        item.storage_path = e.full_path;
        item.original_path =
            e.full_path.substr(0, e.full_path.size() - m_Suffix.size());
        item.display_name = basename_str(item.original_path);
        item.policy_name = "suffix";
        out.push_back(std::move(item));
      }
    }
    return out;
  }

private:
  IVfsBackend &m_Vfs;
  std::string m_Suffix;
};

// ============================================================================
// 2. XattrTrashPolicy: tags `user.giraffa.trashed=1` (fallback to `.trashed`)
// ============================================================================
class XattrTrashPolicy final : public ITrashPolicy {
public:
  XattrTrashPolicy(IVfsBackend &vfs, std::string attr_name)
      : m_Vfs(vfs), m_AttrName(std::move(attr_name)),
        m_Fallback(vfs, ".trashed") {}

  std::string_view policy_name() const noexcept override { return "xattr"; }

  std::optional<TrashedItem> move_to_trash(std::string_view path) override {
    if (!m_Vfs.exists(path) || is_trashed(path)) {
      return std::nullopt;
    }
    if (m_Vfs.set_xattr(path, m_AttrName, "1")) {
      TrashedItem item;
      item.original_path = std::string(path);
      item.storage_path = std::string(path);
      item.display_name = basename_str(path);
      item.policy_name = "xattr";
      return item;
    }
    // Portable fallback if host FS (e.g. tmpfs without xattr) rejects setxattr
    return m_Fallback.move_to_trash(path);
  }

  bool restore(const TrashedItem &item) override {
    if (item.policy_name == "suffix") {
      return m_Fallback.restore(item);
    }
    if (!m_Vfs.exists(item.storage_path)) {
      return false;
    }
    return m_Vfs.remove_xattr(item.storage_path, m_AttrName);
  }

  bool is_trashed(std::string_view path) const override {
    if (auto v = m_Vfs.get_xattr(path, m_AttrName); v && *v == "1") {
      return true;
    }
    return m_Fallback.is_trashed(path);
  }

  std::vector<TrashedItem>
  list_trashed(std::string_view dir_path) const override {
    std::vector<TrashedItem> out;
    for (const auto &e : m_Vfs.list_dir(dir_path)) {
      if (auto v = m_Vfs.get_xattr(e.full_path, m_AttrName); v && *v == "1") {
        TrashedItem item;
        item.original_path = e.full_path;
        item.storage_path = e.full_path;
        item.display_name = e.name;
        item.policy_name = "xattr";
        out.push_back(std::move(item));
      } else if (m_Fallback.is_trashed(e.full_path)) {
        TrashedItem item;
        item.storage_path = e.full_path;
        item.original_path =
            e.full_path.substr(0, e.full_path.size() - std::string(".trashed").size());
        item.display_name = basename_str(item.original_path);
        item.policy_name = "suffix";
        out.push_back(std::move(item));
      }
    }
    return out;
  }

private:
  IVfsBackend &m_Vfs;
  std::string m_AttrName;
  SuffixTrashPolicy m_Fallback;
};

// ============================================================================
// 3. VaultTrashPolicy: relocates into dedicated vault dir + `.meta` sidecar
// ============================================================================
class VaultTrashPolicy final : public ITrashPolicy {
public:
  VaultTrashPolicy(IVfsBackend &vfs, std::string vault_dir)
      : m_Vfs(vfs), m_VaultDir(std::move(vault_dir)) {
    while (m_VaultDir.size() > 1 && m_VaultDir.back() == '/') {
      m_VaultDir.pop_back();
    }
  }

  std::string_view policy_name() const noexcept override { return "vault"; }

  std::optional<TrashedItem> move_to_trash(std::string_view path) override {
    if (!m_Vfs.exists(path)) {
      return std::nullopt;
    }
    m_Vfs.mkdir_p(m_VaultDir);
    const std::uint64_t id = s_Counter.fetch_add(1, std::memory_order_relaxed);
    const std::string name = basename_str(path);
    const std::string dst =
        m_VaultDir + "/" + std::to_string(id) + "_" + name;
    if (!m_Vfs.rename(path, dst)) {
      return std::nullopt;
    }

    const std::string meta_path = dst + ".meta";
    const std::string meta_txt(path);
    const std::span<const std::uint8_t> bytes(
        reinterpret_cast<const std::uint8_t *>(meta_txt.data()),
        meta_txt.size());
    (void)m_Vfs.write_bytes(meta_path, bytes);

    TrashedItem item;
    item.original_path = std::string(path);
    item.storage_path = dst;
    item.display_name = name;
    item.policy_name = "vault";
    return item;
  }

  bool restore(const TrashedItem &item) override {
    if (!m_Vfs.exists(item.storage_path)) {
      return false;
    }
    const bool ok = m_Vfs.rename(item.storage_path, item.original_path);
    if (ok) {
      (void)m_Vfs.remove_file(item.storage_path + ".meta");
    }
    return ok;
  }

  bool is_trashed(std::string_view path) const override {
    return path.starts_with(m_VaultDir + "/");
  }

  std::vector<TrashedItem>
  list_trashed(std::string_view /*dir_path*/) const override {
    std::vector<TrashedItem> out;
    if (!m_Vfs.exists(m_VaultDir)) {
      return out;
    }
    for (const auto &e : m_Vfs.list_dir(m_VaultDir)) {
      if (e.name.ends_with(".meta")) {
        continue;
      }
      TrashedItem item;
      item.storage_path = e.full_path;
      item.policy_name = "vault";
      if (auto meta = m_Vfs.read_bytes(e.full_path + ".meta")) {
        item.original_path.assign(reinterpret_cast<const char *>(meta->data()),
                                  meta->size());
        item.display_name = basename_str(item.original_path);
      } else {
        item.original_path = e.full_path;
        item.display_name = e.name;
      }
      out.push_back(std::move(item));
    }
    return out;
  }

private:
  IVfsBackend &m_Vfs;
  std::string m_VaultDir;
  static inline std::atomic<std::uint64_t> s_Counter{1};
};

} // namespace

std::unique_ptr<ITrashPolicy> create_suffix_trash_policy(IVfsBackend &vfs,
                                                         std::string suffix) {
  return std::make_unique<SuffixTrashPolicy>(vfs, std::move(suffix));
}

std::unique_ptr<ITrashPolicy>
create_xattr_trash_policy(IVfsBackend &vfs, std::string attr_name) {
  return std::make_unique<XattrTrashPolicy>(vfs, std::move(attr_name));
}

std::unique_ptr<ITrashPolicy>
create_vault_trash_policy(IVfsBackend &vfs, std::string vault_dir) {
  return std::make_unique<VaultTrashPolicy>(vfs, std::move(vault_dir));
}

std::unique_ptr<ITrashPolicy> make_trash_policy(std::string_view policy_name,
                                                IVfsBackend &vfs,
                                                std::string vault_dir) {
  if (policy_name == "xattr") {
    return create_xattr_trash_policy(vfs);
  }
  if (policy_name == "vault") {
    return create_vault_trash_policy(vfs, std::move(vault_dir));
  }
  return create_suffix_trash_policy(vfs);
}

} // namespace giraffa::vfs
