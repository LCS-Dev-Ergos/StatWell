//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/protocol/snapshot_store.cpp
 * @brief Verifies snapshot leases, atomic publication and runtime trust checks.
 */
//===------------------------------------------------------------------------------------------===//

#include "protocol/snapshot_store.hpp"

#include "protocol/snapshot.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <latch>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

#if defined(__APPLE__)
#include <spawn.h>
#include <sys/wait.h>

extern char** environ;
#endif

namespace {
namespace fs = std::filesystem;
using statwell::read_cached_snapshot;
using statwell::SnapshotStore;

void expect(bool condition, std::string_view description) {
  if (!condition) {
    throw std::runtime_error(std::string(description));
  }
}

template <class Operation> void expect_rejected(const Operation& operation, std::string_view what) {
  try {
    operation();
  } catch (const std::runtime_error&) {
    return;
  }
  throw std::runtime_error(std::string(what));
}

class FixtureDirectory {
public:
  FixtureDirectory() {
    std::string pattern = "/tmp/statwell-store.XXXXXX";
    const auto* created = ::mkdtemp(pattern.data());
    expect(created != nullptr, "Could not create runtime directory fixture");
    path = created;
  }

  FixtureDirectory(const FixtureDirectory&) = delete;
  FixtureDirectory& operator=(const FixtureDirectory&) = delete;

  ~FixtureDirectory() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }

  fs::path path;
};

std::string snapshot_document(std::uint64_t sequence) {
  auto snapshot = statwell::make_oneshot_snapshot({123'456, {}});
  snapshot.sequence = sequence;
  return statwell::render_snapshot(snapshot);
}

void write_fixture(const fs::path& path, std::string_view content, mode_t mode = 0600) {
  {
    std::ofstream out(path);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    expect(static_cast<bool>(out), "Could not write runtime file fixture");
  }
  expect(::chmod(path.c_str(), mode) == 0, "Could not set runtime fixture permissions");
}

void check_lease_and_publication(const fs::path& root) {
  const auto runtime = root / "lease";
  const auto document_path = runtime / "snapshot.json";
  const auto first = snapshot_document(1);
  statwell::SnapshotReader reader;
  statwell::detail::RuntimeFd observed;
  expect(!read_cached_snapshot(runtime.string()) && !fs::exists(runtime),
         "An absent runtime directory is a cache miss without creation");

  {
    SnapshotStore owner(runtime.string());
    expect(!read_cached_snapshot(runtime.string()), "An active owner can be warming up");
    expect_rejected([&] { (void)SnapshotStore(runtime.string()); },
                    "A second owner obtained the exclusive lease");
    owner.publish(first);
    const auto cached = read_cached_snapshot(runtime.string());
    expect(cached && cached->content == first && cached->decoded.sequence == 1,
           "The active lease exposes a fully decoded publication");
    const auto* initial = reader.read(runtime.string(), &observed);
    struct stat pinned{};
    struct stat current{};
    expect(::fstat(observed.get(), &pinned) == 0 && ::stat(document_path.c_str(), &current) == 0 &&
               pinned.st_dev == current.st_dev && pinned.st_ino == current.st_ino,
           "The observer must receive the validated snapshot inode");
    expect(initial && initial->sequence == 1, "The polling reader missed the first publication");
    const auto* repeated = reader.read(runtime.string());
    expect(repeated && repeated->sequence == 1, "An unchanged publication disappeared");
    const auto mode = fs::status(document_path).permissions();
    expect(mode == (fs::perms::owner_read | fs::perms::owner_write),
           "The snapshot file does not use group or other permissions");
    expect_rejected([&] { owner.publish(R"({"schema_version":1,"metrics":{}})"); },
                    "The writer accepted an invalid document");
    const auto preserved = read_cached_snapshot(runtime.string());
    expect(preserved && preserved->content == first, "A rejected publication preserves the cache");

    write_fixture(document_path, first, 0644);
    expect_rejected([&] { (void)reader.read(runtime.string(), &observed); },
                    "Identical bytes bypassed the permission check");
    expect(observed.get() < 0, "A rejected publication retained its observation handle");
    auto changed = first;
    changed.front() = '!';
    write_fixture(document_path, changed);
    expect_rejected([&] { (void)reader.read(runtime.string()); },
                    "A same-size invalid edit reused a previous decode");
    owner.publish(snapshot_document(2));
    const auto* updated = reader.read(runtime.string(), &observed);
    expect(updated && updated->sequence == 2, "The reader missed a replacement after recovery");
  }

  expect(!reader.read(runtime.string(), &observed) && observed.get() < 0,
         "The reader retained a publication after lease loss");
  expect(fs::exists(document_path) && !read_cached_snapshot(runtime.string()),
         "An idle lock hides the previous publication");
  SnapshotStore successor(runtime.string());
  expect(!fs::exists(document_path) && !read_cached_snapshot(runtime.string()),
         "A new lease clears stale content before publication");
  successor.publish(first);
  successor.remove_snapshot();
  expect(!fs::exists(document_path) && !read_cached_snapshot(runtime.string()),
         "Shutdown removes the publication while retaining the lease");
}

void check_recovery(const fs::path& root) {
  const auto runtime = root / "recovery";
  const auto original_mask = ::umask(0777);
  {
    SnapshotStore owner(runtime.string());
    ::umask(original_mask);
    owner.publish(snapshot_document(1));
    write_fixture(runtime / ".statwell-123-4.tmp", "partial");
    write_fixture(runtime / ".statwell-backup.tmp", "preserve");
    expect_rejected([&] { (void)SnapshotStore(runtime.string()); }, "Competing publisher started");
    expect(fs::exists(runtime / ".statwell-123-4.tmp"), "Contender removed a live temporary");
  }
  SnapshotStore successor(runtime.string());
  expect(!fs::exists(runtime / ".statwell-123-4.tmp") &&
             fs::exists(runtime / ".statwell-backup.tmp"),
         "Recovery must remove only reserved temporary entries");
}

void check_legacy_and_generation(const fs::path& root) {
  const auto runtime = root / "legacy";
  const auto named_lock = runtime / "daemon.lock";
  const auto document_path = runtime / "snapshot.json";
  fs::create_directory(runtime);
  expect(::chmod(runtime.c_str(), 0700) == 0, "Could not set legacy directory mode");
  write_fixture(named_lock, "");
  const auto old_document = snapshot_document(1);
  write_fixture(document_path, old_document);

  const statwell::detail::RuntimeFd old_lock(::open(named_lock.c_str(), O_RDWR | O_CLOEXEC));
  expect(old_lock.get() >= 0 && ::flock(old_lock.get(), LOCK_EX | LOCK_NB) == 0,
         "Could not establish a legacy owner");
  const auto legacy = read_cached_snapshot(runtime.string());
  expect(legacy && legacy->content == old_document, "Legacy owner locks remain readable");
  expect_rejected([&] { (void)SnapshotStore(runtime.string()); },
                  "A modern owner displaced an active legacy daemon");
  expect(::flock(old_lock.get(), LOCK_UN) == 0, "Could not release the legacy owner");
  expect(!read_cached_snapshot(runtime.string()), "The crashed legacy cache is idle");

  SnapshotStore successor(runtime.string());
  struct stat old_inode{};
  struct stat current_inode{};
  expect(::fstat(old_lock.get(), &old_inode) == 0 &&
             ::stat(named_lock.c_str(), &current_inode) == 0 && old_inode.st_nlink == 0 &&
             old_inode.st_ino != current_inode.st_ino,
         "A new generation installs a distinct owner-lock inode");
  expect(::flock(old_lock.get(), LOCK_EX | LOCK_NB) == -1 && errno == EWOULDBLOCK,
         "A legacy contender with a stale descriptor cannot restart against the old generation");
  expect(!read_cached_snapshot(runtime.string()), "The new lease cannot expose the old snapshot");
  const auto new_document = snapshot_document(2);
  successor.publish(new_document);
  const auto current = read_cached_snapshot(runtime.string());
  expect(current && current->content == new_document, "The new lease exposes only its publication");
}

void check_ancestry(const fs::path& root) {
  const auto target = root / "trusted";
  const auto alias = root / "alias";
  const auto replaceable = root / "replaceable";
  fs::create_directory(target);
  fs::create_directory(replaceable);
  expect(::chmod(replaceable.c_str(), 0777) == 0, "Could not create an untrusted ancestor fixture");
  fs::create_directory_symlink(target, alias);
  fs::create_directory_symlink(target, replaceable / "route");

  const auto blocked = replaceable / "route" / "runtime";
  expect_rejected([&] { (void)SnapshotStore(blocked.string()); },
                  "A replaceable ancestor was trusted");
  expect(!fs::exists(target / "runtime"), "Rejected ancestry cannot create a runtime directory");

  const auto final_path = target / "runtime";
  SnapshotStore owner((alias / "runtime").string());
  const auto document = snapshot_document(1);
  owner.publish(document);
  const auto dotted = read_cached_snapshot((final_path / "." / ".." / "runtime").string());
  expect(dotted && dotted->content == document,
         "A trusted intermediate alias and dot components preserve the pinned path");

  const auto leaf_alias = root / "leaf-alias";
  fs::create_directory_symlink(final_path, leaf_alias);
  expect_rejected([&] { (void)read_cached_snapshot((leaf_alias / ".").string()); },
                  "A final symlink was followed");
  fs::rename(final_path, target / "renamed");
  const auto next = snapshot_document(2);
  owner.publish(next);
  const auto moved = read_cached_snapshot((target / "renamed").string());
  expect(!fs::exists(final_path) && moved && moved->content == next,
         "Publication remains bound to the opened directory descriptor");
}

void check_untrusted_files(const fs::path& root) {
  const auto runtime = root / "files";
  fs::create_directory(runtime);
  expect(::chmod(runtime.c_str(), 0700) == 0, "Could not set runtime directory permissions");
  const auto outside = root / "outside";
  write_fixture(outside, "outside sentinel", 0644);

  const auto lock = runtime / "daemon.lock";
  fs::create_hard_link(outside, lock);
  expect_rejected([&] { (void)SnapshotStore(runtime.string()); },
                  "A hard-linked daemon lock was accepted");
  expect((fs::status(outside).permissions() & fs::perms::others_read) != fs::perms::none,
         "A rejected lock was left unchanged");
  fs::remove(lock);

  expect(::mkfifo(lock.c_str(), 0600) == 0, "Could not create lock FIFO fixture");
  expect_rejected([&] { (void)read_cached_snapshot(runtime.string()); },
                  "A lock FIFO was accepted");
  fs::remove(lock);
  SnapshotStore owner(runtime.string());

  const auto document_path = runtime / "snapshot.json";
  expect(::mkfifo(document_path.c_str(), 0600) == 0, "Could not create snapshot FIFO fixture");
  expect_rejected([&] { (void)read_cached_snapshot(runtime.string()); },
                  "A snapshot FIFO was accepted");
  fs::remove(document_path);

  fs::create_symlink(outside, document_path);
  expect_rejected([&] { (void)read_cached_snapshot(runtime.string()); },
                  "A snapshot symlink was followed");
  owner.publish(snapshot_document(1));
  expect(!fs::is_symlink(document_path) && fs::file_size(outside) == 16,
         "Atomic publication replaces the symlink without modifying its target");

  fs::remove(document_path);
  write_fixture(document_path, std::string(statwell::snapshot_max_bytes + 1U, 'x'));
  expect_rejected([&] { (void)read_cached_snapshot(runtime.string()); },
                  "An oversized snapshot was accepted");
  write_fixture(document_path, R"({"schema_version":1,"metrics":{}})");
  expect_rejected([&] { (void)read_cached_snapshot(runtime.string()); },
                  "A corrupt document was accepted as an active cache");
  write_fixture(document_path, snapshot_document(1), 0644);
  expect_rejected([&] { (void)read_cached_snapshot(runtime.string()); },
                  "A group-readable snapshot was accepted");
}

void check_unlinked_snapshot(const fs::path& root) {
  const auto runtime = root / "pinned-file";
  const auto named = runtime / "snapshot.json";
  SnapshotStore owner(runtime.string());
  owner.publish(snapshot_document(1));
  const statwell::detail::RuntimeFd first(::open(named.c_str(), O_RDONLY | O_CLOEXEC));
  expect(first.get() >= 0, "Could not pin a snapshot file fixture");

  const auto extra_link = runtime / "extra";
  fs::create_hard_link(named, extra_link);
  expect_rejected([&] { (void)read_cached_snapshot(runtime.string()); },
                  "A snapshot with an extra hard link was accepted");
  fs::remove(extra_link);

  owner.publish(snapshot_document(2));
  expect(statwell::detail::runtime_file_metadata(first.get(),
                                                 statwell::detail::RuntimeFileKind::pinned)
                 .st_nlink == 0,
         "A correctly opened reader can finish reading an atomically replaced file");
}

void check_atomic_readers(const fs::path& root) {
  const auto runtime = root / "concurrent";
  const auto first = snapshot_document(1);
  const auto second = snapshot_document(2);
  SnapshotStore owner(runtime.string());
  owner.publish(first);

  std::latch started(1);
  std::exception_ptr failure;
  std::jthread reader([&](const std::stop_token& stop) {
    started.count_down();
    try {
      do {
        const auto cached = read_cached_snapshot(runtime.string());
        expect(cached && (cached->content == first || cached->content == second),
               "A concurrent reader observed partial or missing bytes");
      } while (!stop.stop_requested());
    } catch (...) {
      failure = std::current_exception();
    }
  });
  started.wait();
  for (unsigned int generation = 0; generation < 24; ++generation) {
    owner.publish(generation % 2 == 0 ? second : first);
  }
  reader.request_stop();
  reader.join();
  if (failure) {
    std::rethrow_exception(failure);
  }
}

#if defined(__APPLE__)
void grant_acl(const fs::path& path, std::string grant) {
  std::string program = "/bin/chmod";
  std::string operation = "+a";
  std::string name = path.string();
  std::array<char*, 5> arguments{program.data(), operation.data(), grant.data(), name.data(),
                                 nullptr};
  pid_t child{};
  expect(::posix_spawn(&child, program.c_str(), nullptr, nullptr, arguments.data(), environ) == 0,
         "Could not apply Darwin ACL fixture");
  int status{};
  expect(::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
         "Could not set ACL fixture permissions");
}

void check_darwin_acls(const fs::path& root) {
  const auto ancestor = root / "acl-ancestor";
  fs::create_directory(ancestor);
  grant_acl(ancestor, "everyone allow delete_child");
  expect_rejected([&] { (void)SnapshotStore((ancestor / "runtime").string()); },
                  "An ACL granting child deletion was trusted");
  expect(!fs::exists(ancestor / "runtime"), "ACL checks precede runtime directory creation");

  SnapshotStore owner((root / "acl-file").string());
  owner.publish(snapshot_document(1));
  grant_acl(root / "acl-file" / "snapshot.json", "everyone allow read");
  expect_rejected([&] { (void)read_cached_snapshot((root / "acl-file").string()); },
                  "A snapshot with an external read ACL was accepted");
}
#endif
} // namespace

int main() try {
  const FixtureDirectory fixture;
  check_lease_and_publication(fixture.path);
  check_recovery(fixture.path);
  check_legacy_and_generation(fixture.path);
  check_ancestry(fixture.path);
  check_untrusted_files(fixture.path);
  check_unlinked_snapshot(fixture.path);
  check_atomic_readers(fixture.path);
#if defined(__APPLE__)
  check_darwin_acls(fixture.path);
#endif
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
