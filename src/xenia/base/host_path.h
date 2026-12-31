/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_HOST_PATH_H_
#define XENIA_BASE_HOST_PATH_H_

#include <string>
#include <string_view>
#include <utility>

#include "libretro/core_dir_list.h"
#include "libretro/core_host_file.h"
#include "libretro/core_path.h"

namespace xe {

// A path on the host, in UTF-8 everywhere, as the frontend gives them. A type
// of its own, so that none of the guest's is taken for one.
class HostPath {
 public:
  HostPath() = default;
  explicit HostPath(std::string path) : text_(std::move(path)) {}
  explicit HostPath(std::string_view path) : text_(path) {}
  explicit HostPath(const char* path) : text_(path) {}

  const std::string& str() const { return text_; }
  const char* c_str() const { return text_.c_str(); }
  bool empty() const { return text_.empty(); }
  void clear() { text_.clear(); }

  // What is at |below| from there, which starts with no slash.
  HostPath& operator/=(std::string_view below) {
    if (xe_path_joins(text_.data(), text_.size())) {
      text_ += '/';
    }
    text_ += below;
    return *this;
  }
  friend HostPath operator/(HostPath path, std::string_view below) {
    path /= below;
    return path;
  }
  friend bool operator==(const HostPath& a, const HostPath& b) {
    return a.text_ == b.text_;
  }

  // Its last name, and that one's end from the dot on. Of this path's memory.
  std::string_view name() const {
    return std::string_view(text_).substr(
        xe_path_name(text_.data(), text_.size()));
  }
  std::string_view extension() const {
    return std::string_view(text_).substr(
        xe_path_extension(text_.data(), text_.size()));
  }
  HostPath parent() const {
    return HostPath(std::string_view(text_).substr(
        0, xe_path_parent(text_.data(), text_.size())));
  }

  bool Exists() const { return xe_host_exists(c_str()) == 1; }
  bool IsDirectory() const {
    xe_file_facts facts;
    return xe_file_facts_read(c_str(), &facts) && facts.directory;
  }
  bool IsFile() const {
    xe_file_facts facts;
    return xe_file_facts_read(c_str(), &facts) && !facts.directory;
  }
  // Whether both are the same there, by whatever name.
  bool IsSame(const HostPath& other) const {
    uint64_t id[2], other_id[2];
    return xe_host_identity(c_str(), id) &&
           xe_host_identity(other.c_str(), other_id) && id[0] == other_id[0] &&
           id[1] == other_id[1];
  }
  // Whether it is a directory after this. Those above it are made too.
  bool MakeDirectory() const {
    int there;
    return xe_host_make_directory(c_str(), &there) || there;
  }

 private:
  std::string text_;
};

}  // namespace xe

#endif  // XENIA_BASE_HOST_PATH_H_
